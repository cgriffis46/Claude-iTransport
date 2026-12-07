/*
 * sensors.cpp — the board's HTS221 (humidity, temperature; I2C 0x5F) and
 * LPS22HB (pressure; 0x5D) on I2C2, through isensor's hts221 and lps35hw
 * drivers (the LPS22HB has the LPS35HW's registers: lps35hw's
 * lps22hb_ref_test checks the driver against ST's lps22hb-pid) on
 * itransport's Stm32HalI2CTransport (interrupt transfers, a CMSIS-RTOS2
 * mutex for the bus, thread flags for the completions).
 *
 * One thread runs both drivers' main() every SENSOR_POLL_MS: each is a
 * non-blocking state machine timed by the tick, so neither waits for the
 * other. The HTS221 at 1 Hz, read each second; the LPS22HB in one-shot mode,
 * a measurement each second (the driver's period). The readings are copied
 * to 32-bit values the other threads read whole.
 */
#include <math.h>
#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "config.h"
#include "log.h"
#include "sensors.h"
#include "Stm32HalI2CTransport.h"
#include "hts221.h"
#include "lps35hw.h"

namespace {

SensorValues g_v = {NAN, NAN, NAN, NAN, false, false, 0, 0};
osMutexId_t g_i2c = nullptr;
uint32_t g_htsAt = 0, g_lpsAt = 0;

void sensorThread(void *) {
	HTS221::hts221_param_t hp = {};
	hp.odr = HTS221::hts221_odr_1hz;
	hp.period_ms = 1000;
	static HTS221::hts221<Stm32HalI2CTransport> hts(hp, &hi2c2, static_cast<uint8_t>(HTS221_I2C_ADDR), g_i2c);
	LPS35HW::lps35hw_param_t lp = {};
	lp.odr = LPS35HW::lps35hw_odr_0hz;   // one-shot: the chip measures when asked
	static LPS35HW::lps35hw<Stm32HalI2CTransport> lps(lp, &hi2c2, static_cast<uint8_t>(LPS35HW_ADDR), g_i2c);

	bool htsSeen = false, lpsSeen = false;
	for (;;) {
		const uint32_t now = osKernelGetTickCount();
		hts.main(now);
		lps.main(now);
		if (hts.newData()) {
			g_v.tempC = hts.getTemperature();
			g_v.humidityPct = hts.getHumidity();
			g_htsAt = now;
			++g_v.htsReadings;
			if (!htsSeen) {
				htsSeen = true;
				char a[24], b[24];
				log_printf("[sensors] HTS221: %s C, %s %%RH", log_num(g_v.tempC, 1, a), log_num(g_v.humidityPct, 1, b));
			}
		}
		if (lps.newData()) {
			float t, p;
			lps.tempPressure(&t, &p);
			g_v.lpsTempC = t;
			g_v.pressureHpa = p;
			g_lpsAt = now;
			++g_v.lpsReadings;
			if (!lpsSeen) {
				lpsSeen = true;
				char a[24], b[24];
				log_printf("[sensors] LPS22HB: %s hPa, %s C", log_num(p, 2, a), log_num(t, 1, b));
			}
		}
		const bool htsOk = g_v.htsReadings != 0 && now - g_htsAt < SENSOR_STALE_MS;
		const bool lpsOk = g_v.lpsReadings != 0 && now - g_lpsAt < SENSOR_STALE_MS;
		if (!htsOk && g_v.htsOk) log_printf("[sensors] HTS221: no reading for %lu ms", static_cast<unsigned long>(SENSOR_STALE_MS));
		if (!lpsOk && g_v.lpsOk) log_printf("[sensors] LPS22HB: no reading for %lu ms", static_cast<unsigned long>(SENSOR_STALE_MS));
		if (!htsOk) g_v.tempC = g_v.humidityPct = NAN;
		if (!lpsOk) g_v.pressureHpa = g_v.lpsTempC = NAN;
		g_v.htsOk = htsOk;
		g_v.lpsOk = lpsOk;
		osDelay(SENSOR_POLL_MS);
	}
}

} // namespace

void sensors_start() {
	if (!board_i2c2_init()) {
		log_printf("[sensors] I2C2 didn't start: no sensors");
		return;
	}
	osMutexAttr_t m = {};
	m.name = "i2c2";
	m.attr_bits = osMutexPrioInherit;
	g_i2c = osMutexNew(&m);
	osThreadAttr_t a = {};
	a.name = "sensors";
	a.stack_size = 1024;
	a.priority = osPriorityNormal;
	if (g_i2c == nullptr || osThreadNew(sensorThread, nullptr, &a) == nullptr) {
		log_printf("[sensors] no thread or mutex (FreeRTOS heap)");
		return;
	}
	log_printf("[sensors] I2C2 at 100 kHz: HTS221 at 0x5F, LPS22HB at 0x5D");
}

SensorValues sensors_values() {
	return g_v;
}

void sensors_stats() {
	const SensorValues v = g_v;
	char a[24], b[24], c[24], d[24];
	log_printf("[stats] sensors: HTS221 %s %s C %s %%RH (%lu readings), LPS22HB %s %s hPa %s C (%lu)",
	           v.htsOk ? "ok" : "NONE", log_num(v.tempC, 1, a), log_num(v.humidityPct, 1, b),
	           static_cast<unsigned long>(v.htsReadings), v.lpsOk ? "ok" : "NONE", log_num(v.pressureHpa, 2, c),
	           log_num(v.lpsTempC, 1, d), static_cast<unsigned long>(v.lpsReadings));
}
