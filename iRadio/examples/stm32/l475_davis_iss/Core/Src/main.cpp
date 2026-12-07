/*
 * main.cpp: l475_davis_iss, a simulated Davis Vantage Pro2 ISS on a
 * B-L475E-IOT01A (the SPSGRF-915 module's SPIRIT1), for a Davis console.
 *
 *   IssTransmitter (the packets, the VP2 sequence, the hop table)
 *     -> IssSender (on the station's schedule, (41 + id) / 16 s)
 *     -> spirit1<L475SpiBlockTransport> (SPI3, GPIO3 as nIRQ)
 *
 * Bare metal, no RTOS: one loop. It runs the radio and the sender, sends
 * the log, feeds the watchdog, and sleeps (WFI) whenever the radio has
 * nothing under way; the SysTick (1 ms), the SPI, UART and radio
 * interrupts wake it. Time for the schedule is the RTC on the LSE crystal
 * (Stm32RtcClock, 16384 ticks a second), so the interval is the crystal's
 * (20 ppm), not the MSI's. A packet goes out at most about a millisecond
 * after its time (the SysTick).
 *
 * The station: transmitter ID ISS_TX_ID (1..8, default 1), US band.
 * Temperature and humidity are the board's own HTS221 (I2C2, hts221<>
 * from isensor), read once a second; until it has a reading, or while it
 * has failed, they go out as "no sensor" (the console shows dashes). The
 * board has no anemometer, rain gauge, UV or solar sensor: by default
 * those go out as "no sensor" too. ISS_DEBUG (a level) makes them up, for
 * testing a console (weather()):
 *   0  nothing made up (default)
 *   1  wind 2..18 mph turning, a rain tip every 3 minutes, UV, solar
 *   2  fixed: 50.0 F, 30 % RH, 10 mph from 90 degrees, with level 1's rest
 *   3  the sweep: 30/50/70/90 F, 20/40/60/80 % RH, 5/10/15/20 mph from 90
 *      degrees, 5 minutes each, repeated, with level 1's rain, UV, solar
 *
 * The log (115200 8N1 on the ST-LINK's virtual COM port): the radio's
 * part number at start, a line per packet, stats every minute.
 *
 * Run on the board with a Vantage Vue console (2026-12-06), the HTS221's
 * temperature and humidity shown as sent; built here with GCC 14 (xPack) against
 * STM32CubeL4's HAL and CMSIS. The pins are ST's SubGhz example's and
 * BSP's (main.h).
 */
#include "main.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "DavisIss.h"
#include "I2CTransport.h"
#include "hts221.h"
#include "DavisIssSender.h"
#include "SpiBlockTransport.h"
#include "Stm32RtcClock.h"
#include "spirit1.h"

#ifndef ISS_TX_ID
#define ISS_TX_ID 1   /* the transmitter ID the console is set to, 1..8 */
#endif
#ifndef ISS_DEBUG
#define ISS_DEBUG 0   /* made-up weather: 0 none, 1 wind/rain/UV/solar, 2 fixed, 3 sweep (see above) */
#endif
#if defined(ISS_SWEEP) || defined(ISS_FIXED_WEATHER)
#error "ISS_SWEEP and ISS_FIXED_WEATHER are now ISS_DEBUG=3 and ISS_DEBUG=2"
#endif
#if ISS_DEBUG < 0 || ISS_DEBUG > 3
#error "ISS_DEBUG is 0..3"
#endif
#if ISS_TX_ID < 1 || ISS_TX_ID > 8
#error "ISS_TX_ID is 1..8"
#endif

using namespace DAVIS;

static SPI_HandleTypeDef hspi3;
static I2C_HandleTypeDef hi2c2;
static UART_HandleTypeDef huart1;
static RTC_HandleTypeDef hrtc;
static IWDG_HandleTypeDef hiwdg;
static bool g_lse = false;

// ---- the SPIRIT1's SPI, without an RTOS --------------------------------------
// Stm32HalSpiBlockTransport's HAL calls on SpiBlockTransport's own (polled)
// bus hooks instead of FreeRtosTransport's mutex and thread flags. Ends in
// Stm32SpiItCallbacks.cpp's HAL callbacks.
class L475SpiBlockTransport : public SpiBlockTransport {
public:
	L475SpiBlockTransport(SPI_HandleTypeDef* hspi, GPIO_TypeDef* csPort, uint16_t csPin)
		: SpiBlockTransport(hspi, csPort, csPin, nullptr) {}

protected:
	bool halTransmit(uint8_t* tx, uint16_t len) override {
		return HAL_SPI_Transmit_IT(spi(), tx, len) == HAL_OK;
	}
	bool halReceive(uint8_t* rx, uint16_t len) override {
		// a transmit-only header leaves bytes in the L4's receive FIFO
		for (int i = 0; i < 8 && (spi()->Instance->SR & SPI_SR_RXNE) != 0U; ++i) {
			(void)*reinterpret_cast<volatile uint8_t*>(&spi()->Instance->DR);
		}
		__HAL_SPI_CLEAR_OVRFLAG(spi());
		memset(rx, 0, len);   // HAL_SPI_Receive_IT() clocks the buffer out on MOSI
		return HAL_SPI_Receive_IT(spi(), rx, len) == HAL_OK;
	}
	void halCsLow() override { HAL_GPIO_WritePin(static_cast<GPIO_TypeDef*>(csPort_), csPin_, GPIO_PIN_RESET); }
	void halCsHigh() override { HAL_GPIO_WritePin(static_cast<GPIO_TypeDef*>(csPort_), csPin_, GPIO_PIN_SET); }

private:
	SPI_HandleTypeDef* spi() const { return static_cast<SPI_HandleTypeDef*>(busHandle_); }
};

// itransport's I2CTransport with the HAL's interrupt calls and no RTOS (as
// Stm32HalI2CTransport, without FreeRtosTransport): completion through
// Stm32I2CItCallbacks.cpp. checkDevice()'s HAL_I2C_IsDeviceReady() blocks
// for 2 tries of at most 10 ms, at start-up and after a failure.
class L475I2CTransport : public I2CTransport {
public:
	L475I2CTransport(I2C_HandleTypeDef* hi2c, uint8_t addr7) : I2CTransport(hi2c, addr7, nullptr) {}

protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t n) override {
		return HAL_I2C_Mem_Write_IT(i2c(), devAddr8bit_, reg, I2C_MEMADD_SIZE_8BIT, p, n) == HAL_OK;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t n) override {
		return HAL_I2C_Mem_Read_IT(i2c(), devAddr8bit_, reg, I2C_MEMADD_SIZE_8BIT, p, n) == HAL_OK;
	}
	bool halMasterTransmit(uint8_t* p, uint16_t n) override {
		return HAL_I2C_Master_Transmit_IT(i2c(), devAddr8bit_, p, n) == HAL_OK;
	}
	bool halMasterReceive(uint8_t* p, uint16_t n) override {
		return HAL_I2C_Master_Receive_IT(i2c(), devAddr8bit_, p, n) == HAL_OK;
	}
	bool halIsDeviceReady(uint32_t trials, uint32_t timeout) override {
		return HAL_I2C_IsDeviceReady(i2c(), devAddr8bit_, trials, timeout) == HAL_OK;
	}

private:
	I2C_HandleTypeDef* i2c() const { return static_cast<I2C_HandleTypeDef*>(busHandle_); }
};

struct L475RadioPins : spirit::iPins {
	void shutdown(bool on) override {
		HAL_GPIO_WritePin(RADIO_SDN_PORT, RADIO_SDN_PIN, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
	}
};

// ---- the log: a ring, sent by interrupt from the loop -------------------------
static char g_ring[4096];
static volatile uint32_t g_head = 0, g_tail = 0;   // written by the loop only
static uint32_t g_dropped = 0;
static char g_txbuf[256];

static void logLine(const char* fmt, ...) {
	char line[256];   // the stats line is about 200
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof line, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n >= (int)sizeof line) n = sizeof line - 1;
	const uint32_t used = g_head - g_tail;
	if (used + (uint32_t)n > sizeof g_ring) { ++g_dropped; return; }
	for (int i = 0; i < n; ++i) g_ring[(g_head + (uint32_t)i) % sizeof g_ring] = line[i];
	g_head += (uint32_t)n;
}
static void logPump() {
	if (g_head == g_tail || huart1.gState != HAL_UART_STATE_READY) return;
	uint32_t n = g_head - g_tail;
	if (n > sizeof g_txbuf) n = sizeof g_txbuf;
	for (uint32_t i = 0; i < n; ++i) g_txbuf[i] = g_ring[(g_tail + i) % sizeof g_ring];
	if (HAL_UART_Transmit_IT(&huart1, (uint8_t*)g_txbuf, (uint16_t)n) == HAL_OK) g_tail += n;
}

// ---- the made-up weather -------------------------------------------------------
#if ISS_DEBUG >= 1
static int32_t triangle(uint32_t t, uint32_t period, int32_t lo, int32_t hi) {   // lo..hi..lo
	const uint32_t p = t % period, half = period / 2;
	const int32_t span = hi - lo;
	return p < half ? lo + (int32_t)((int64_t)span * p / half) : hi - (int32_t)((int64_t)span * (p - half) / half);
}
#endif
#if ISS_DEBUG == 3
static constexpr uint32_t kSweepSteps = 4, kSweepSecs = 300;
static inline uint32_t sweepStep(uint32_t s) { return (s / kSweepSecs) % kSweepSteps; }
#endif
// "-12.3" (rounded to tenths), or "--" for NAN: newlib-nano's printf has no %f.
static const char* tenths(char* buf, float v) {
	if (isnan(v)) return "--";
	int32_t t = (int32_t)(v * 10.0f + (v < 0 ? -0.5f : 0.5f));
	const char* sign = t < 0 ? "-" : "";
	if (t < 0) t = -t;
	snprintf(buf, 16, "%s%ld.%ld", sign, (long)(t / 10), (long)(t % 10));
	return buf;
}

// The board's HTS221, or NAN ("no sensor") without a reading.
static float g_boardC = NAN, g_boardRh = NAN;

// What the packets carry at second s: the board's HTS221, and whatever
// ISS_DEBUG makes up. At level 0 the rest is "no sensor".
static IssSensors weather(uint32_t s) {
	IssSensors x = issNoSensors();
	x.tempF = isnan(g_boardC) ? NAN : g_boardC * 9.0f / 5.0f + 32.0f;
	x.humidityPct = g_boardRh;
	(void)s;
#if ISS_DEBUG >= 1
	x.anemometer = true;
	x.windMph = (uint8_t)triangle(s, 600, 2, 18);
	x.windDirDeg = (float)((s / 10u) % 360u);
	x.rainGauge = true;
	x.rainTips = (uint8_t)((s / 180u) & 0x7F);                    // a tip every 3 minutes
	x.rainSecs = 180.0f;
	x.uvIndex = 3.2f;
	x.solarWm2 = (float)triangle(s, 1200, 100, 800);
	x.batteryLow = false;
#endif
#if ISS_DEBUG == 2
	// fixed values, to read a console's scaling from what it shows
	x.tempF = 50.0f;
	x.humidityPct = 30.0f;
	x.windMph = 10;
	x.windDirDeg = 90.0f;
#endif
#if ISS_DEBUG == 3
	// steps of 5 minutes, to read a console's scaling at several points
	static const int16_t kT[kSweepSteps] = { 300, 500, 700, 900 };   // tenths of a degree F
	static const int16_t kH[kSweepSteps] = { 200, 400, 600, 800 };   // tenths of a percent
	const uint32_t i = sweepStep(s);
	x.tempF = (float)kT[i] / 10.0f;
	x.humidityPct = (float)kH[i] / 10.0f;
	x.windMph = (uint8_t)(5u + 5u * i);
	x.windDirDeg = 90.0f;
#endif
	return x;
}

static const char* const kDebugWeather[4] = {
	" ISS_DEBUG 0 (only the HTS221; no wind, rain, UV or solar),",
	" ISS_DEBUG 1 (made-up wind, rain, UV and solar),",
	" ISS_DEBUG 2 (fixed weather: 50.0 F, 30 % RH, 10 mph from 90),",
	" ISS_DEBUG 3 (sweep: 4 steps of 5 minutes),",
};

// ---- the board -----------------------------------------------------------------
static void SystemClock_Config();
static void MX_GPIO_Init();
static void MX_SPI3_Init();
static void MX_I2C2_Init();
static void MX_USART1_Init();
static void MX_RTC_Init();
static void MX_IWDG_Init();

static L475RadioPins g_pins;
static spirit1_param_t radioParam() {
	spirit1_param_t p = spirit1_default_param(&g_pins);
	p.baseHz = channelHz(davis_band_us, 0);
	p.bitRate = 19200;
	p.fdevHz = 9900;           // Davis's deviation (DeKay's notes; the RFM69 receivers use 9.9 kHz)
	p.chFltHz = 100000;
	p.mod = spirit::Mod::Fsk;
	p.powerDbm = 11.6f;
	p.preambleBytes = 1;
	p.syncBytes = 1;
	p.syncWord = 0xFF000000;   // SYNC1 = 0xFF: 8 more bits of '1' before the frame
	p.payloadLen = 18;         // buildAirFrame(raw, 10)
	p.irqPin = true;
	p.pollMs = 1;
	return p;
}

static spirit1<L475SpiBlockTransport>* g_radio = nullptr;

int main() {
	HAL_Init();
	SystemClock_Config();
	MX_GPIO_Init();
	MX_USART1_Init();
	MX_SPI3_Init();
	MX_I2C2_Init();
	MX_RTC_Init();
	MX_IWDG_Init();

	static Stm32RtcClock clock(&hrtc);
	static spirit1<L475SpiBlockTransport> radio(radioParam(), &hspi3, RADIO_CS_PORT, RADIO_CS_PIN);
	g_radio = &radio;
	static IssTransmitter tx;
	tx.begin((uint8_t)(ISS_TX_ID - 1), davis_band_us);
	static IssSender<spirit1<L475SpiBlockTransport>> sender(radio, tx, clock.ticksPerSecond());
	HTS221::hts221_param_t rhParam = {};
	rhParam.odr = HTS221::hts221_odr_1hz;
	rhParam.period_ms = 1000;
	static HTS221::hts221<L475I2CTransport> rh(rhParam, &hi2c2, (uint8_t)HTS221_I2C_ADDR);

	logLine("\r\nl475_davis_iss: Davis VP2 ISS, transmitter ID %d, US band,%s %lu ticks/s from the %s\r\n",
		ISS_TX_ID, kDebugWeather[ISS_DEBUG], (unsigned long)clock.ticksPerSecond(), g_lse ? "LSE crystal" : "LSI (NO LSE: timing is off by up to a few %)");

	bool started = false, wasFailed = false, rhWasFailed = false, rhSeen = false;
	uint32_t lastStats = 0, lastSent = 0;
	for (;;) {
		const uint32_t ms = HAL_GetTick();
		HAL_IWDG_Refresh(&hiwdg);   // the loop is never blocked: every wait in it has a timeout

		radio.main(ms);
		rh.main(ms);
		if (rh.newData()) {
			g_boardC = rh.getTemperature();
			g_boardRh = rh.getHumidity();
			if (!rhSeen) {
				rhSeen = true;
				char t[16], h[16];
				logLine("%lu HTS221: first reading %s C, %s %% RH (the stats line shows the latest)\r\n", (unsigned long)ms,
					tenths(t, g_boardC), tenths(h, g_boardRh));
			}
		}
		if (rh.failed() != rhWasFailed) {
			rhWasFailed = rh.failed();
			if (rhWasFailed) {
				g_boardC = NAN;
				g_boardRh = NAN;
				logLine("%lu HTS221: FAILED (no answer, wrong ID or no new data; stale restarts %lu): sending no temperature or humidity\r\n",
					(unsigned long)ms, (unsigned long)rh.staleRestarts());
			} else {
				logLine("%lu HTS221: back\r\n", (unsigned long)ms);
			}
		}
		if (!started && radio.ready()) {
			const spirit1_stats_t& st = radio.stats();
			logLine("%lu radio: SPIRIT1 part 0x%02X version 0x%02X, at %lu Hz\r\n", (unsigned long)ms,
				st.partNumber, st.version, (unsigned long)radio.frequency());
			sender.setSensors(weather(ms / 1000u));
			sender.begin(clock.now(), clock.ticksPerSecond());   // the first packet a second from now
			started = true;
		}
		if (radio.failed() != wasFailed) {
			wasFailed = radio.failed();
			const spirit1_stats_t& st = radio.stats();
			if (wasFailed)
				logLine("%lu radio: FAILED, restarting (faults %lu; state %u, op %u kind %u reg 0x%02X, MC_STATE0 0x%02X,"
					" IRQ_STATUS0 0x%02X)\r\n", (unsigned long)ms, (unsigned long)st.faults, st.failState, st.failOp,
					st.failOpKind, st.failAddr, st.failMc, st.failIrq0);
			else
				logLine("%lu radio: back (faults %lu)\r\n", (unsigned long)ms, (unsigned long)st.faults);
		}
		if (started) {
#if ISS_DEBUG == 3
			static uint32_t lastStep = 0xFFFFFFFFu;
			if (sweepStep(ms / 1000u) != lastStep) {
				lastStep = sweepStep(ms / 1000u);
				const IssSensors x = weather(ms / 1000u);
				logLine("%lu SWEEP step %lu of 4: sending %d.%d F, %d %% RH, %u mph for 5 minutes\r\n", (unsigned long)ms,
					(unsigned long)(lastStep + 1), (int)x.tempF, (int)(x.tempF * 10.0f) % 10, (int)x.humidityPct, x.windMph);
			}
#endif
			sender.setSensors(weather(ms / 1000u));
			sender.poll(clock.now());
		}
		uint32_t firedMs;
		if (radio.takeSent(&firedMs)) {
			HAL_GPIO_WritePin(LED2_PORT, LED2_PIN, GPIO_PIN_RESET);
			const uint8_t* r = sender.lastRaw();
			logLine("%lu tx %lu ch %2u %lu Hz: %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X\r\n",
				(unsigned long)firedMs, (unsigned long)sender.stats().sent, sender.lastChannel(),
				(unsigned long)radio.actualHz(channelHz(davis_band_us, sender.lastChannel())),
				r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9]);
		}
		if (radio.sending()) HAL_GPIO_WritePin(LED2_PORT, LED2_PIN, GPIO_PIN_SET);
		if (started && (int32_t)(ms - lastStats) >= 60000) {
			lastStats = ms;
			const auto& s = sender.stats();
			char tc[16], tf[16], th[16];
			logLine("%lu HTS221: %s C = %s F, %s %% RH sent (readings %lu, stale restarts %lu)\r\n", (unsigned long)ms,
				tenths(tc, g_boardC), tenths(tf, isnan(g_boardC) ? NAN : g_boardC * 9.0f / 5.0f + 32.0f), tenths(th, g_boardRh),
				(unsigned long)rh.readings(), (unsigned long)rh.staleRestarts());
			logLine("%lu stats: sent %lu (%lu in the last minute), skipped %lu, load fails %lu, latest %lu ticks late,"
				" radio faults %lu, VCO lock fails %lu, TX FIFO flags %lu, log lines dropped %lu\r\n",
				(unsigned long)ms, (unsigned long)s.sent, (unsigned long)(s.sent - lastSent), (unsigned long)s.skipped,
				(unsigned long)s.loadFails, (unsigned long)s.maxLateTicks, (unsigned long)radio.stats().faults,
				(unsigned long)radio.stats().lockFails, (unsigned long)radio.stats().txFifoErrors, (unsigned long)g_dropped);
			lastSent = s.sent;
		}
		logPump();

		// Sleep only while the radio waits for something (a packet to load,
		// its time, the end of a send, a restart): with its register ops
		// under way, a transfer that lands just before WFI would wait for
		// the next SysTick, a millisecond an op.
		if (radio.ready() || radio.armed() || radio.sending() || radio.failed()) __WFI();
	}
}

// ---- interrupts ------------------------------------------------------------------
extern "C" {
void SysTick_Handler(void) { HAL_IncTick(); }
void SPI3_IRQHandler(void) { HAL_SPI_IRQHandler(&hspi3); }
void I2C2_EV_IRQHandler(void) { HAL_I2C_EV_IRQHandler(&hi2c2); }
void I2C2_ER_IRQHandler(void) { HAL_I2C_ER_IRQHandler(&hi2c2); }
void USART1_IRQHandler(void) { HAL_UART_IRQHandler(&huart1); }
void EXTI9_5_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(RADIO_IRQ_PIN); }
void HAL_GPIO_EXTI_Callback(uint16_t pin) {
	if (pin == RADIO_IRQ_PIN && g_radio != nullptr) g_radio->onIrq();
}
void HardFault_Handler(void) { for (;;) {} }   // the watchdog resets it
// newlib's stdio, pulled in by vsnprintf(), never reaches a file here
int _write(int, char*, int) { return -1; }
int _read(int, char*, int) { return -1; }
int _close(int) { return -1; }
int _lseek(int, int, int) { return -1; }
void Error_Handler(void) {
	__disable_irq();
	for (;;) {}   // the watchdog (once started) resets it
}
}

// ---- set-up (as CubeMX would write it) ----------------------------------------------
// 80 MHz from the MSI through the PLL (ST's SubGhz example), the MSI
// trimmed by the LSE (MSIPLLEN) when the LSE runs; the RTC on the LSE.
static void SystemClock_Config() {
	RCC_OscInitTypeDef osc = {};
	RCC_ClkInitTypeDef clk = {};

	__HAL_RCC_PWR_CLK_ENABLE();
	HAL_PWR_EnableBkUpAccess();
	__HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);
	osc.OscillatorType = RCC_OSCILLATORTYPE_LSE;
	osc.LSEState = RCC_LSE_ON;
	g_lse = HAL_RCC_OscConfig(&osc) == HAL_OK;   // times out after LSE_STARTUP_TIMEOUT (5 s)
	if (!g_lse) {
		osc = RCC_OscInitTypeDef{};
		osc.OscillatorType = RCC_OSCILLATORTYPE_LSI;
		osc.LSIState = RCC_LSI_ON;
		if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();
	}

	osc = RCC_OscInitTypeDef{};
	osc.OscillatorType = RCC_OSCILLATORTYPE_MSI;
	osc.MSIState = RCC_MSI_ON;
	osc.MSIClockRange = RCC_MSIRANGE_6;   // 4 MHz
	osc.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
	osc.PLL.PLLState = RCC_PLL_ON;
	osc.PLL.PLLSource = RCC_PLLSOURCE_MSI;
	osc.PLL.PLLM = 1;
	osc.PLL.PLLN = 40;
	osc.PLL.PLLR = 2;
	osc.PLL.PLLP = 7;
	osc.PLL.PLLQ = 4;
	if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();

	clk.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
	clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
	clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
	clk.APB1CLKDivider = RCC_HCLK_DIV1;
	clk.APB2CLKDivider = RCC_HCLK_DIV1;
	if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_4) != HAL_OK) Error_Handler();
	if (g_lse) HAL_RCCEx_EnableMSIPLLMode();

	RCC_PeriphCLKInitTypeDef pc = {};
	pc.PeriphClockSelection = RCC_PERIPHCLK_RTC | RCC_PERIPHCLK_USART1 | RCC_PERIPHCLK_I2C2;
	pc.I2c2ClockSelection = RCC_I2C2CLKSOURCE_PCLK1;   // 80 MHz: what ST's BSP timing is for
	pc.RTCClockSelection = g_lse ? RCC_RTCCLKSOURCE_LSE : RCC_RTCCLKSOURCE_LSI;
	pc.Usart1ClockSelection = RCC_USART1CLKSOURCE_PCLK2;
	if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) Error_Handler();
}

static void MX_GPIO_Init() {
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_GPIOC_CLK_ENABLE();
	__HAL_RCC_GPIOE_CLK_ENABLE();
	GPIO_InitTypeDef g = {};

	// SDN high first: the radio held shut down until spirit1 starts it
	HAL_GPIO_WritePin(RADIO_SDN_PORT, RADIO_SDN_PIN, GPIO_PIN_SET);
	HAL_GPIO_WritePin(RADIO_CS_PORT, RADIO_CS_PIN, GPIO_PIN_SET);
	HAL_GPIO_WritePin(LED2_PORT, LED2_PIN, GPIO_PIN_RESET);
	g.Pin = RADIO_SDN_PIN | RADIO_CS_PIN | LED2_PIN;
	g.Mode = GPIO_MODE_OUTPUT_PP;
	g.Pull = GPIO_NOPULL;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	HAL_GPIO_Init(GPIOB, &g);

	g.Pin = RADIO_IRQ_PIN;
	g.Mode = GPIO_MODE_IT_FALLING;
	g.Pull = GPIO_NOPULL;
	HAL_GPIO_Init(RADIO_IRQ_PORT, &g);
	HAL_NVIC_SetPriority(RADIO_IRQ_IRQn, 2, 0);
	HAL_NVIC_EnableIRQ(RADIO_IRQ_IRQn);
}

static void MX_SPI3_Init() {
	__HAL_RCC_SPI3_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Pin = RADIO_SCK_PIN | RADIO_MISO_PIN | RADIO_MOSI_PIN;
	g.Mode = GPIO_MODE_AF_PP;
	g.Pull = GPIO_NOPULL;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	g.Alternate = GPIO_AF6_SPI3;
	HAL_GPIO_Init(RADIO_SCK_PORT, &g);

	hspi3.Instance = SPI3;
	hspi3.Init.Mode = SPI_MODE_MASTER;
	hspi3.Init.Direction = SPI_DIRECTION_2LINES;
	hspi3.Init.DataSize = SPI_DATASIZE_8BIT;
	hspi3.Init.CLKPolarity = SPI_POLARITY_LOW;    // mode 0, as ST's spsgrf_io.c
	hspi3.Init.CLKPhase = SPI_PHASE_1EDGE;
	hspi3.Init.NSS = SPI_NSS_SOFT;
	hspi3.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_16;   // 5 MHz, as ST's
	hspi3.Init.FirstBit = SPI_FIRSTBIT_MSB;
	hspi3.Init.TIMode = SPI_TIMODE_DISABLE;
	hspi3.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
	hspi3.Init.CRCPolynomial = 7;
	hspi3.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
	hspi3.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
	if (HAL_SPI_Init(&hspi3) != HAL_OK) Error_Handler();
	HAL_NVIC_SetPriority(SPI3_IRQn, 1, 0);
	HAL_NVIC_EnableIRQ(SPI3_IRQn);
}

// I2C2 as ST's BSP (stm32l475e_iot01.c): PB10 SCL, PB11 SDA, AF4, open drain
// with the internal pull-ups, timing 0x00702681 (100 kHz from 80 MHz),
// analog filter on. The HTS221 shares it with the board's other sensors.
static void MX_I2C2_Init() {
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_I2C2_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Pin = I2C2_SCL_PIN | I2C2_SDA_PIN;
	g.Mode = GPIO_MODE_AF_OD;
	g.Pull = GPIO_PULLUP;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	g.Alternate = GPIO_AF4_I2C2;
	HAL_GPIO_Init(I2C2_PORT, &g);

	hi2c2.Instance = I2C2;
	hi2c2.Init.Timing = 0x00702681;
	hi2c2.Init.OwnAddress1 = 0;
	hi2c2.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
	hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
	hi2c2.Init.OwnAddress2 = 0;
	hi2c2.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
	hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
	hi2c2.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
	if (HAL_I2C_Init(&hi2c2) != HAL_OK) Error_Handler();
	HAL_I2CEx_ConfigAnalogFilter(&hi2c2, I2C_ANALOGFILTER_ENABLE);
	HAL_NVIC_SetPriority(I2C2_EV_IRQn, 3, 0);
	HAL_NVIC_EnableIRQ(I2C2_EV_IRQn);
	HAL_NVIC_SetPriority(I2C2_ER_IRQn, 3, 0);
	HAL_NVIC_EnableIRQ(I2C2_ER_IRQn);
}

static void MX_USART1_Init() {
	__HAL_RCC_USART1_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Pin = VCP_TX_PIN | VCP_RX_PIN;
	g.Mode = GPIO_MODE_AF_PP;
	g.Pull = GPIO_PULLUP;
	g.Speed = GPIO_SPEED_FREQ_HIGH;
	g.Alternate = GPIO_AF7_USART1;
	HAL_GPIO_Init(VCP_PORT, &g);

	huart1.Instance = USART1;
	huart1.Init.BaudRate = 115200;
	huart1.Init.WordLength = UART_WORDLENGTH_8B;
	huart1.Init.StopBits = UART_STOPBITS_1;
	huart1.Init.Parity = UART_PARITY_NONE;
	huart1.Init.Mode = UART_MODE_TX_RX;
	huart1.Init.HwFlowCtl = UART_HWCONTROL_NONE;
	huart1.Init.OverSampling = UART_OVERSAMPLING_16;
	huart1.Init.OneBitSampling = UART_ONE_BIT_SAMPLE_DISABLE;
	huart1.AdvancedInit.AdvFeatureInit = UART_ADVFEATURE_NO_INIT;
	if (HAL_UART_Init(&huart1) != HAL_OK) Error_Handler();
	HAL_NVIC_SetPriority(USART1_IRQn, 3, 0);
	HAL_NVIC_EnableIRQ(USART1_IRQn);
}

// 16384 ticks a second (PREDIV_A 1, PREDIV_S 16383): the station's
// interval, (41 + id) / 16 s, is a whole number of them. The calendar
// starts at 2000-01-01 00:00:00; Stm32RtcClock counts from there.
static void MX_RTC_Init() {
	__HAL_RCC_RTC_ENABLE();
	hrtc.Instance = RTC;
	hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
	hrtc.Init.AsynchPrediv = 1;
	hrtc.Init.SynchPrediv = 16383;
	hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
	hrtc.Init.OutPutRemap = RTC_OUTPUT_REMAP_NONE;
	hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
	hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
	if (HAL_RTC_Init(&hrtc) != HAL_OK) Error_Handler();
	RTC_TimeTypeDef t = {};
	RTC_DateTypeDef d = {};
	d.WeekDay = RTC_WEEKDAY_SATURDAY;
	d.Month = RTC_MONTH_JANUARY;
	d.Date = 1;
	d.Year = 0;
	if (HAL_RTC_SetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK) Error_Handler();
	if (HAL_RTC_SetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK) Error_Handler();
}

// About 4 s (LSI 32 kHz / 64 / 2000).
static void MX_IWDG_Init() {
	hiwdg.Instance = IWDG;
	hiwdg.Init.Prescaler = IWDG_PRESCALER_64;
	hiwdg.Init.Window = IWDG_WINDOW_DISABLE;
	hiwdg.Init.Reload = 2000;
	if (HAL_IWDG_Init(&hiwdg) != HAL_OK) Error_Handler();
}
