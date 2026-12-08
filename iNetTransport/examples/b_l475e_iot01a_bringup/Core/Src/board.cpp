/*
 * board.cpp — clocks, pins and peripherals of the B-L475E-IOT01A for the
 * Wi-Fi bring-up: what CubeMX would generate, written out so the firmware
 * needs no CubeMX project. See main.h for the pin map. SPI3's settings and
 * the module's pins are ST's es_wifi_io.c's (SPI_WIFI_MspInit, SPI_WIFI_Init).
 */

#include "main.h"
#include "board.h"
#include "config.h"
#include "HttpDate.h"

SPI_HandleTypeDef  hspi3;
#if BRINGUP_RETAIN_FRAM
SPI_HandleTypeDef  hspi1;
#endif
UART_HandleTypeDef huart1;
RNG_HandleTypeDef  hrng;
QSPI_HandleTypeDef hqspi;
I2C_HandleTypeDef  hi2c2;
RTC_HandleTypeDef  hrtc;

static int s_lseOk = 0;
static int s_qspiOk = 0;
static int s_rtcOk = 0;
static int s_rtcSet = 0;
static uint32_t s_resetFlags = 0;

// Interrupts that call FreeRTOS: numerically at or above
// configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY (5).
static const uint32_t kIrqPriority = 6;

// A HAL call failed during start-up, before the log is up.
extern "C" void Error_Handler(void) {
	__disable_irq();
	for (;;) {
		HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
		for (volatile uint32_t i = 0; i < 400000; ++i) {}
	}
}

// ---- HAL time base on TIM6, leaving SysTick to FreeRTOS ----

extern "C" HAL_StatusTypeDef HAL_InitTick(uint32_t TickPriority) {
	__HAL_RCC_TIM6_CLK_ENABLE();
	// TIM6 is on APB1; with the APB1 prescaler at 1 it counts at PCLK1.
	const uint32_t clk = HAL_RCC_GetPCLK1Freq();
	TIM6->CR1 = 0;
	TIM6->PSC = clk / 1000000U - 1U;   // 1 MHz
	TIM6->ARR = 1000U - 1U;            // 1 kHz
	TIM6->EGR = TIM_EGR_UG;
	TIM6->SR = 0;
	TIM6->DIER = TIM_DIER_UIE;
	TIM6->CR1 = TIM_CR1_CEN;
	HAL_NVIC_SetPriority(TIM6_DAC_IRQn, TickPriority, 0);
	HAL_NVIC_EnableIRQ(TIM6_DAC_IRQn);
	uwTickPrio = TickPriority;
	return HAL_OK;
}

extern "C" void HAL_SuspendTick(void) { TIM6->DIER &= ~TIM_DIER_UIE; }
extern "C" void HAL_ResumeTick(void) { TIM6->DIER |= TIM_DIER_UIE; }

extern "C" void TIM6_DAC_IRQHandler(void) {
	if (TIM6->SR & TIM_SR_UIF) {
		TIM6->SR = 0;
		HAL_IncTick();
	}
}

// ---- clocks ----

void board_clock_init(void) {
	s_resetFlags = RCC->CSR;
	__HAL_RCC_CLEAR_RESET_FLAGS();

	__HAL_RCC_PWR_CLK_ENABLE();
	if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK) Error_Handler();

	// The LSE (the board's 32.768 kHz crystal) trims the MSI to crystal accuracy. If it
	// doesn't start, the factory-trimmed MSI (about 1 %) still does.
	HAL_PWR_EnableBkUpAccess();
	__HAL_RCC_LSEDRIVE_CONFIG(RCC_LSEDRIVE_LOW);
	RCC_OscInitTypeDef lse = {};
	lse.OscillatorType = RCC_OSCILLATORTYPE_LSE;
	lse.LSEState = RCC_LSE_ON;
	lse.PLL.PLLState = RCC_PLL_NONE;
	s_lseOk = HAL_RCC_OscConfig(&lse) == HAL_OK;

	// MSI 4 MHz -> PLL x40 (160 MHz) /2 -> 80 MHz. Q /4: 40 MHz for the RNG
	// (board_rng_init), which wants at most 48 MHz.
	RCC_OscInitTypeDef osc = {};
	osc.OscillatorType = RCC_OSCILLATORTYPE_MSI;
	osc.MSIState = RCC_MSI_ON;
	osc.MSICalibrationValue = RCC_MSICALIBRATION_DEFAULT;
	osc.MSIClockRange = RCC_MSIRANGE_6;
	osc.PLL.PLLState = RCC_PLL_ON;
	osc.PLL.PLLSource = RCC_PLLSOURCE_MSI;
	osc.PLL.PLLM = 1;
	osc.PLL.PLLN = 40;
	osc.PLL.PLLP = RCC_PLLP_DIV7;
	osc.PLL.PLLQ = RCC_PLLQ_DIV4;
	osc.PLL.PLLR = RCC_PLLR_DIV2;
	if (HAL_RCC_OscConfig(&osc) != HAL_OK) Error_Handler();

	RCC_ClkInitTypeDef clk = {};
	clk.ClockType = RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_PCLK1 | RCC_CLOCKTYPE_PCLK2;
	clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
	clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
	clk.APB1CLKDivider = RCC_HCLK_DIV1;
	clk.APB2CLKDivider = RCC_HCLK_DIV1;
	if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_4) != HAL_OK) Error_Handler();

	if (s_lseOk) HAL_RCCEx_EnableMSIPLLMode();
}

int board_lse_ok(void) { return s_lseOk; }

const char *board_reset_cause(void) {
	if (s_resetFlags & RCC_CSR_FWRSTF) return "firewall";
	if (s_resetFlags & RCC_CSR_OBLRSTF) return "option bytes";
	if (s_resetFlags & RCC_CSR_LPWRRSTF) return "low power";
	if (s_resetFlags & RCC_CSR_WWDGRSTF) return "window watchdog";
	if (s_resetFlags & RCC_CSR_IWDGRSTF) return "watchdog";
	if (s_resetFlags & RCC_CSR_SFTRSTF) return "software";
	if (s_resetFlags & RCC_CSR_BORRSTF) return "power on / brown-out";
	if (s_resetFlags & RCC_CSR_PINRSTF) return "reset pin";
	return "unknown";
}

// ---- peripherals ----

static void gpio_init(void) {
	__HAL_RCC_GPIOA_CLK_ENABLE();
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_GPIOC_CLK_ENABLE();
	__HAL_RCC_GPIOD_CLK_ENABLE();
	__HAL_RCC_GPIOE_CLK_ENABLE();

	// Outputs, their levels set first. The module held in reset until the
	// driver lets it go; WAKEUP at its level; the other two SPI3 devices
	// deselected (SPIRIT1 shut down, SPBTLE-RF held in reset) so neither
	// drives MISO.
	HAL_GPIO_WritePin(WIFI_CS_GPIO_Port, WIFI_CS_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(WIFI_RST_GPIO_Port, WIFI_RST_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(WIFI_WAKE_GPIO_Port, WIFI_WAKE_Pin, WIFI_WAKE_HIGH ? GPIO_PIN_SET : GPIO_PIN_RESET);
	HAL_GPIO_WritePin(SPIRIT_CS_GPIO_Port, SPIRIT_CS_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(SPIRIT_SDN_GPIO_Port, SPIRIT_SDN_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(BLE_CS_GPIO_Port, BLE_CS_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(BLE_RST_GPIO_Port, BLE_RST_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(LED_GPIO_Port, LED_Pin, GPIO_PIN_RESET);

	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_OUTPUT_PP;
	g.Pull = GPIO_NOPULL;
	g.Speed = GPIO_SPEED_FREQ_MEDIUM;   // ST: medium for NSS
	g.Pin = WIFI_CS_Pin;
	HAL_GPIO_Init(WIFI_CS_GPIO_Port, &g);
	g.Speed = GPIO_SPEED_FREQ_LOW;
	g.Pin = WIFI_RST_Pin;
	HAL_GPIO_Init(WIFI_RST_GPIO_Port, &g);
	g.Pin = WIFI_WAKE_Pin | SPIRIT_CS_Pin | SPIRIT_SDN_Pin | LED_Pin;   // all on GPIOB
	HAL_GPIO_Init(GPIOB, &g);
	g.Pin = BLE_CS_Pin;
	HAL_GPIO_Init(BLE_CS_GPIO_Port, &g);
	g.Pin = BLE_RST_Pin;
	HAL_GPIO_Init(BLE_RST_GPIO_Port, &g);

	// CMD/DATA READY: the module drives it; each rise is an interrupt.
	g.Mode = GPIO_MODE_IT_RISING;
	g.Pull = GPIO_NOPULL;
	g.Pin = WIFI_READY_Pin;
	HAL_GPIO_Init(WIFI_READY_GPIO_Port, &g);
	HAL_NVIC_SetPriority(EXTI1_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(EXTI1_IRQn);
}

static void spi3_init(void) {
	hspi3.Instance = SPI3;
	hspi3.Init.Mode = SPI_MODE_MASTER;
	hspi3.Init.Direction = SPI_DIRECTION_2LINES;
	hspi3.Init.DataSize = SPI_DATASIZE_16BIT;
	hspi3.Init.CLKPolarity = SPI_POLARITY_LOW;
	hspi3.Init.CLKPhase = SPI_PHASE_1EDGE;
	hspi3.Init.NSS = SPI_NSS_SOFT;
	hspi3.Init.BaudRatePrescaler = WIFI_SPI_PRESCALER;
	hspi3.Init.FirstBit = SPI_FIRSTBIT_MSB;
	hspi3.Init.TIMode = SPI_TIMODE_DISABLE;
	hspi3.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
	hspi3.Init.CRCPolynomial = 7;
	hspi3.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
	hspi3.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
	if (HAL_SPI_Init(&hspi3) != HAL_OK) Error_Handler();
}

#if BRINGUP_RETAIN_FRAM
// The Arduino header's SPI (SPI1): an SPI FRAM for the retained PLC tags.
// CS (D10, PA2) high before the pin becomes an output, so the chip never
// sees a select it didn't get. 80 MHz / 8 = 10 MHz (MB85RS and FM25V parts
// take 20 MHz or more: general knowledge). Only when called.
int board_spi1_init(void) {
	HAL_GPIO_WritePin(FRAM_CS_GPIO_Port, FRAM_CS_Pin, GPIO_PIN_SET);
	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_OUTPUT_PP;
	g.Pull = GPIO_PULLUP;
	g.Speed = GPIO_SPEED_FREQ_MEDIUM;
	g.Pin = FRAM_CS_Pin;
	HAL_GPIO_Init(FRAM_CS_GPIO_Port, &g);
	hspi1.Instance = SPI1;
	hspi1.Init.Mode = SPI_MODE_MASTER;
	hspi1.Init.Direction = SPI_DIRECTION_2LINES;
	hspi1.Init.DataSize = SPI_DATASIZE_8BIT;
	hspi1.Init.CLKPolarity = SPI_POLARITY_LOW;
	hspi1.Init.CLKPhase = SPI_PHASE_1EDGE;
	hspi1.Init.NSS = SPI_NSS_SOFT;
	hspi1.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_8;
	hspi1.Init.FirstBit = SPI_FIRSTBIT_MSB;
	hspi1.Init.TIMode = SPI_TIMODE_DISABLE;
	hspi1.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
	hspi1.Init.CRCPolynomial = 7;
	hspi1.Init.CRCLength = SPI_CRC_LENGTH_DATASIZE;
	hspi1.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
	return HAL_SPI_Init(&hspi1) == HAL_OK;
}
#endif

uint32_t board_spi_hz(void) {
	const uint32_t shift = (hspi3.Init.BaudRatePrescaler >> SPI_CR1_BR_Pos) + 1U; // /2 .. /256
	return HAL_RCC_GetPCLK1Freq() >> shift;   // SPI3 is on APB1
}

static void uart1_init(void) {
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
}

// The MX25R6435F, as ST's BSP_QSPI_Init() sets the peripheral up before the
// flash is configured: 80 MHz / 3 = 26.7 MHz (the chip's limit outside its
// high-performance mode is 33 MHz: ST's comment), FIFO threshold 4, sampled
// half a cycle late, 8 MB, CS high a cycle between commands, mode 0.
// QspiNorFlash moves it to 40 MHz (Stm32QspiBus's fast prescaler) once the
// chip is in high-performance mode. A failure is logged later, not fatal.
static void qspi_init(void) {
	hqspi.Instance = QUADSPI;
	hqspi.Init.ClockPrescaler = 2;
	hqspi.Init.FifoThreshold = 4;
	hqspi.Init.SampleShifting = QSPI_SAMPLE_SHIFTING_HALFCYCLE;
	hqspi.Init.FlashSize = 23 - 1;   // POSITION_VAL(8 MB) - 1
	hqspi.Init.ChipSelectHighTime = QSPI_CS_HIGH_TIME_1_CYCLE;
	hqspi.Init.ClockMode = QSPI_CLOCK_MODE_0;
	s_qspiOk = HAL_QSPI_Init(&hqspi) == HAL_OK;
}

int board_qspi_ok(void) { return s_qspiOk; }

// I2C2 as ST's BSP (stm32l475e_iot01.c) and the l475_davis_iss example:
// PB10 SCL, PB11 SDA (AF4, open drain, the internal pull-ups; the board's
// own resistors aren't known here), I2C2's clock from PCLK1 (80 MHz) and
// ST's timing word for it, 0x00702681 (100 kHz), the analog filter on. The
// HTS221 (0x5F) and LPS22HB (0x5D) are on it, among the board's sensors.
int board_i2c2_init(void) {
	RCC_PeriphCLKInitTypeDef pc = {};
	pc.PeriphClockSelection = RCC_PERIPHCLK_I2C2;
	pc.I2c2ClockSelection = RCC_I2C2CLKSOURCE_PCLK1;
	if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) return 0;
	hi2c2.Instance = I2C2;
	hi2c2.Init.Timing = 0x00702681;
	hi2c2.Init.OwnAddress1 = 0;
	hi2c2.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
	hi2c2.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
	hi2c2.Init.OwnAddress2 = 0;
	hi2c2.Init.OwnAddress2Masks = I2C_OA2_NOMASK;
	hi2c2.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
	hi2c2.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
	if (HAL_I2C_Init(&hi2c2) != HAL_OK) return 0;
	return HAL_I2CEx_ConfigAnalogFilter(&hi2c2, I2C_ANALOGFILTER_ENABLE) == HAL_OK;
}

// ---- the RTC: the time of day, kept through a reset ----
//
// On the LSE (the board's 32.768 kHz crystal: /128 /256 = 1 Hz), or the LSI
// (32 kHz, about 1 %: /128 /250) when the LSE didn't start. The calendar
// keeps running through a reset (the backup domain keeps its power), not
// through a power cut (VBAT isn't backed on this board, general knowledge).
// The backup register DR0 says the calendar was set from a server since the
// backup domain last started (kRtcSetMagic). 24 hour format, UTC, years
// 2000..2099. The callers serialise (clock.cpp's mutex).

static const uint32_t kRtcSetMagic = 0x7C10C5E7;

int board_rtc_init(void) {
	RCC_PeriphCLKInitTypeDef pc = {};
	if (!s_lseOk) {
		RCC_OscInitTypeDef lsi = {};
		lsi.OscillatorType = RCC_OSCILLATORTYPE_LSI;
		lsi.LSIState = RCC_LSI_ON;
		lsi.PLL.PLLState = RCC_PLL_NONE;
		if (HAL_RCC_OscConfig(&lsi) != HAL_OK) return 0;
	}
	// A change of source resets the backup domain (the HAL does it): the
	// calendar and DR0 start again.
	pc.PeriphClockSelection = RCC_PERIPHCLK_RTC;
	pc.RTCClockSelection = s_lseOk ? RCC_RTCCLKSOURCE_LSE : RCC_RTCCLKSOURCE_LSI;
	if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) return 0;
	__HAL_RCC_RTC_ENABLE();
	hrtc.Instance = RTC;
	hrtc.Init.HourFormat = RTC_HOURFORMAT_24;
	hrtc.Init.AsynchPrediv = 127;
	hrtc.Init.SynchPrediv = s_lseOk ? 255 : 249;
	hrtc.Init.OutPut = RTC_OUTPUT_DISABLE;
	hrtc.Init.OutPutRemap = RTC_OUTPUT_REMAP_NONE;
	hrtc.Init.OutPutPolarity = RTC_OUTPUT_POLARITY_HIGH;
	hrtc.Init.OutPutType = RTC_OUTPUT_TYPE_OPENDRAIN;
	// HAL_RTC_Init writes the prescalers and leaves the calendar as it is.
	if (HAL_RTC_Init(&hrtc) != HAL_OK) return 0;
	s_rtcOk = 1;
	s_rtcSet = HAL_RTCEx_BKUPRead(&hrtc, RTC_BKP_DR0) == kRtcSetMagic;
	return 1;
}

int board_rtc_ok(void) { return s_rtcOk; }
int board_rtc_set(void) { return s_rtcOk && s_rtcSet; }

int board_rtc_read(uint32_t *utc) {
	if (!s_rtcOk) return 0;
	RTC_TimeTypeDef t = {};
	RTC_DateTypeDef d = {};
	// The time first: reading it holds the date's shadow register until
	// the date is read (BYPSHAD 0).
	if (HAL_RTC_GetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK || HAL_RTC_GetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK)
		return 0;
	if (d.Month < 1 || d.Month > 12 || d.Date < 1 || t.Hours > 23 || t.Minutes > 59 || t.Seconds > 59) return 0;
	const int32_t days = httpdate::daysFromCivil(2000 + d.Year, d.Month, d.Date);
	*utc = static_cast<uint32_t>(days) * 86400u + t.Hours * 3600u + t.Minutes * 60u + t.Seconds;
	return 1;
}

int board_rtc_write(uint32_t utc) {
	if (!s_rtcOk) return 0;
	const int32_t days = static_cast<int32_t>(utc / 86400);
	int32_t y;
	uint32_t m, dd;
	httpdate::civilFromDays(days, y, m, dd);
	if (y < 2000 || y > 2099) return 0;
	const uint32_t sec = utc % 86400;
	RTC_DateTypeDef d = {};
	d.Year = static_cast<uint8_t>(y - 2000);
	d.Month = static_cast<uint8_t>(m);
	d.Date = static_cast<uint8_t>(dd);
	const uint32_t wd = httpdate::weekday(days);   // 0 Sunday
	d.WeekDay = static_cast<uint8_t>(wd == 0 ? RTC_WEEKDAY_SUNDAY : wd);   // RTC: Monday 1 .. Sunday 7
	RTC_TimeTypeDef t = {};
	t.Hours = static_cast<uint8_t>(sec / 3600);
	t.Minutes = static_cast<uint8_t>(sec / 60 % 60);
	t.Seconds = static_cast<uint8_t>(sec % 60);
	t.DayLightSaving = RTC_DAYLIGHTSAVING_NONE;
	t.StoreOperation = RTC_STOREOPERATION_RESET;
	// Two init-mode entries (the HAL's way); read back, so a midnight
	// between them is caught.
	for (int i = 0; i < 2; ++i) {
		if (HAL_RTC_SetDate(&hrtc, &d, RTC_FORMAT_BIN) != HAL_OK || HAL_RTC_SetTime(&hrtc, &t, RTC_FORMAT_BIN) != HAL_OK)
			return 0;
		uint32_t back = 0;
		if (board_rtc_read(&back) && back - utc <= 2) {
			HAL_RTCEx_BKUPWrite(&hrtc, RTC_BKP_DR0, kRtcSetMagic);
			s_rtcSet = 1;
			return 1;
		}
	}
	return 0;
}

void board_init(void) {
	gpio_init();
	spi3_init();
	uart1_init();
	qspi_init();
}

// The true random number generator, for mbedTLS's entropy
// (iNetTransport/hw/stm32/src/TlsStm32Rng.cpp). Its kernel clock is CLK48,
// taken from the main PLL's Q output (40 MHz). The RNG's clock error
// detection wants its clock above HCLK / 16 (5 MHz): general knowledge of
// RM0351, not checked here. 0 if it didn't start.
int board_rng_init(void) {
	RCC_PeriphCLKInitTypeDef pc = {};
	pc.PeriphClockSelection = RCC_PERIPHCLK_RNG;
	pc.RngClockSelection = RCC_RNGCLKSOURCE_PLL;   // also enables the PLL's 48M1CLK (Q) output
	if (HAL_RCCEx_PeriphCLKConfig(&pc) != HAL_OK) return 0;
	__HAL_RCC_RNG_CLK_ENABLE();
	hrng.Instance = RNG;
	if (HAL_RNG_Init(&hrng) != HAL_OK) return 0;
	uint32_t r;
	return HAL_RNG_GenerateRandomNumber(&hrng, &r) == HAL_OK;
}

// ---- MSP: pins, clocks and NVIC behind each HAL_xxx_Init ----

extern "C" void HAL_MspInit(void) {
	__HAL_RCC_SYSCFG_CLK_ENABLE();
	__HAL_RCC_PWR_CLK_ENABLE();
	HAL_NVIC_SetPriority(PendSV_IRQn, 15, 0);
}

extern "C" void HAL_SPI_MspInit(SPI_HandleTypeDef *h) {
#if BRINGUP_RETAIN_FRAM
	if (h->Instance == SPI1) {   // the Arduino header: PA5 SCK, PA6 MISO, PA7 MOSI, AF5
		__HAL_RCC_SPI1_CLK_ENABLE();
		GPIO_InitTypeDef g = {};
		g.Mode = GPIO_MODE_AF_PP;
		g.Pull = GPIO_NOPULL;
		g.Speed = GPIO_SPEED_FREQ_HIGH;
		g.Alternate = GPIO_AF5_SPI1;
		g.Pin = GPIO_PIN_5 | GPIO_PIN_7;
		HAL_GPIO_Init(GPIOA, &g);
		g.Pull = GPIO_PULLUP;   // MISO: a missing chip reads 0xFF, not noise
		g.Pin = GPIO_PIN_6;
		HAL_GPIO_Init(GPIOA, &g);
		HAL_NVIC_SetPriority(SPI1_IRQn, kIrqPriority, 0);
		HAL_NVIC_EnableIRQ(SPI1_IRQn);
		return;
	}
#endif
	if (h->Instance != SPI3) return;
	__HAL_RCC_SPI3_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_AF_PP;
	g.Pull = GPIO_NOPULL;
	g.Speed = GPIO_SPEED_FREQ_MEDIUM;
	g.Alternate = GPIO_AF6_SPI3;
	g.Pin = GPIO_PIN_10 | GPIO_PIN_12;   // SCK, MOSI
	HAL_GPIO_Init(GPIOC, &g);
	g.Pull = GPIO_PULLUP;                // MISO, pulled up as ST does
	g.Pin = GPIO_PIN_11;
	HAL_GPIO_Init(GPIOC, &g);
	HAL_NVIC_SetPriority(SPI3_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(SPI3_IRQn);
}

extern "C" void HAL_UART_MspInit(UART_HandleTypeDef *h) {
	if (h->Instance != USART1) return;   // ST-LINK virtual COM port
	__HAL_RCC_USART1_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_AF_PP;
	g.Pull = GPIO_PULLUP;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	g.Alternate = GPIO_AF7_USART1;
	g.Pin = GPIO_PIN_6 | GPIO_PIN_7;
	HAL_GPIO_Init(GPIOB, &g);
	// Its interrupt, for the console (Stm32HalUartTransport); the log's
	// blocking transmit before that doesn't use it.
	HAL_NVIC_SetPriority(USART1_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(USART1_IRQn);
}

extern "C" void HAL_I2C_MspInit(I2C_HandleTypeDef *h) {
	if (h->Instance != I2C2) return;
	__HAL_RCC_GPIOB_CLK_ENABLE();
	__HAL_RCC_I2C2_CLK_ENABLE();
	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_AF_OD;
	g.Pull = GPIO_PULLUP;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	g.Alternate = GPIO_AF4_I2C2;
	g.Pin = GPIO_PIN_10 | GPIO_PIN_11;   // SCL, SDA
	HAL_GPIO_Init(GPIOB, &g);
	HAL_NVIC_SetPriority(I2C2_EV_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(I2C2_EV_IRQn);
	HAL_NVIC_SetPriority(I2C2_ER_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(I2C2_ER_IRQn);
}

extern "C" void HAL_QSPI_MspInit(QSPI_HandleTypeDef *h) {
	if (h->Instance != QUADSPI) return;
	// Only from the handle's RESET state: not again when Stm32QspiBus
	// re-initialises it for a clock change.
	__HAL_RCC_QSPI_CLK_ENABLE();
	__HAL_RCC_QSPI_FORCE_RESET();
	__HAL_RCC_QSPI_RELEASE_RESET();
	GPIO_InitTypeDef g = {};
	g.Mode = GPIO_MODE_AF_PP;
	g.Pull = GPIO_NOPULL;
	g.Speed = GPIO_SPEED_FREQ_VERY_HIGH;
	g.Alternate = GPIO_AF10_QUADSPI;
	g.Pin = GPIO_PIN_10 | GPIO_PIN_11 | GPIO_PIN_12 | GPIO_PIN_13 | GPIO_PIN_14 | GPIO_PIN_15;
	HAL_GPIO_Init(GPIOE, &g);
	HAL_NVIC_SetPriority(QUADSPI_IRQn, kIrqPriority, 0);
	HAL_NVIC_EnableIRQ(QUADSPI_IRQn);
}

// ---- interrupt handlers ----

extern "C" void SPI3_IRQHandler(void) { HAL_SPI_IRQHandler(&hspi3); }
#if BRINGUP_RETAIN_FRAM
extern "C" void SPI1_IRQHandler(void) { HAL_SPI_IRQHandler(&hspi1); }   // the FRAM, once board_spi1_init() ran
#endif
extern "C" void QUADSPI_IRQHandler(void) { HAL_QSPI_IRQHandler(&hqspi); }
extern "C" void EXTI1_IRQHandler(void) { HAL_GPIO_EXTI_IRQHandler(WIFI_READY_Pin); }
extern "C" void USART1_IRQHandler(void) { HAL_UART_IRQHandler(&huart1); }
extern "C" void I2C2_EV_IRQHandler(void) { HAL_I2C_EV_IRQHandler(&hi2c2); }
extern "C" void I2C2_ER_IRQHandler(void) { HAL_I2C_ER_IRQHandler(&hi2c2); }
