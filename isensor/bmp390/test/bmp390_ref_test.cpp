/*
 * bmp390_ref_test.cpp
 *
 * Bosch's BMP3 Sensor API (v2.0.6, floating point build) and bmp390<>
 * read the same simulated chip (SimBmp390), for random calibrations and
 * raw readings; the readings must agree. Bosch's API is not part of this
 * repository: build with -DBMP3_DIR=<a clone of
 * github.com/boschsensortec/BMP3_SensorAPI> (CMake does it), or
 *
 *   gcc -c -DBMP3_FLOAT_COMPENSATION -I$BMP3 $BMP3/bmp3.c -o bmp3.o
 *   g++ -std=c++14 -Wall -Wextra -DBMP3_FLOAT_COMPENSATION -I../inc -I. -I$BMP3 -I$IT/inc -I<isensor>/inc \
 *       bmp390_ref_test.cpp bmp3.o $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp -o bmp390_ref_test
 *
 * Temperature is all doubles on both sides and must match exactly.
 * Bosch's pow_bmp3() returns a float, so its pressure differs from the
 * driver's (all doubles) by rounding: allowed 0.001 Pa (seen: 0.00014).
 */

#include <cstdio>
#include <cmath>
#include <random>
#include "bmp390.h"
#include "Bmp390Loop.h"
#undef BMP390_CHIP_ID		// Bosch defines the same name (0x60)
#include "bmp3.h"

using namespace BMP390;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- Bosch's API on the simulated chip ----
static BMP3_INTF_RET_TYPE rd(uint8_t reg, uint8_t* data, uint32_t len, void* p) {
	return static_cast<SimBmp390*>(p)->i2cRead(reg, data, (uint16_t)len) ? BMP3_INTF_RET_SUCCESS : -1;
}
static BMP3_INTF_RET_TYPE wr(uint8_t reg, const uint8_t* data, uint32_t len, void* p) {
	return static_cast<SimBmp390*>(p)->i2cWrite(reg, data, (uint16_t)len) ? BMP3_INTF_RET_SUCCESS : -1;
}
static void delayUs(uint32_t us, void* p) {
	SimBmp390* c = static_cast<SimBmp390*>(p);
	c->now += (us + 999) / 1000;
	c->tick();
}

static bool boschRead(SimBmp390& chip, uint8_t osrP, uint8_t osrT, uint8_t iir, bmp3_data* out) {
	bmp3_dev dev = {};
	dev.intf = BMP3_I2C_INTF; dev.intf_ptr = &chip; dev.read = rd; dev.write = wr; dev.delay_us = delayUs;
	if (bmp3_init(&dev) != BMP3_OK) return false;
	bmp3_settings s = {};
	s.press_en = BMP3_ENABLE; s.temp_en = BMP3_ENABLE;
	s.odr_filter.press_os = osrP; s.odr_filter.temp_os = osrT; s.odr_filter.iir_filter = iir;
	if (bmp3_set_sensor_settings(BMP3_SEL_PRESS_EN | BMP3_SEL_TEMP_EN | BMP3_SEL_PRESS_OS | BMP3_SEL_TEMP_OS | BMP3_SEL_IIR_FILTER, &s, &dev) != BMP3_OK)
		return false;
	s.op_mode = BMP3_MODE_FORCED;
	if (bmp3_set_op_mode(&s, &dev) != BMP3_OK) return false;
	bmp3_status st = {};
	for (int i = 0; i < 200; ++i) {
		dev.delay_us(1000, dev.intf_ptr);
		if (bmp3_get_status(&st, &dev) != BMP3_OK) return false;
		if (st.sensor.drdy_press && st.sensor.drdy_temp) break;
	}
	if (!(st.sensor.drdy_press && st.sensor.drdy_temp)) return false;
	return bmp3_get_sensor_data(BMP3_PRESS_TEMP, out, &dev) >= BMP3_OK;	// a warning: a reading clamped
}

static bool driverRead(SimBmp390& chip, uint8_t osrP, uint8_t osrT, uint8_t iir, double* t, double* p) {
	bmp390_param_t prm = {(bmp390_osr_t)osrP, (bmp390_osr_t)osrT, (bmp390_iir_t)iir, 1000};
	bmp390<LoopI2C> sensor(prm, chip);
	for (int i = 0; i < 1000; ++i) {
		++chip.now;
		sensor.main(chip.now);
		if (sensor.newData()) { sensor.GetTemperature(t); sensor.GetPressure(p); return true; }
	}
	return false;
}

int main() {
	std::mt19937 rng(390);
	auto u = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	// Around a typical-looking calibration (bmp390_test.cpp's), each value
	// moved at random, then raw readings across the useful range.
	const int base[14] = {27504, 19000, -7, -1500, -2700, 35, 0, 25000, 30000, 3, -6, 16000, 3, -55};
	const int spread[14] = {3000, 3000, 20, 2000, 2000, 30, 5, 3000, 3000, 10, 10, 3000, 10, 60};
	int cases = 0, both = 0, tSame = 0, pClose = 0, clampedSame = 0, tClamped = 0;
	double worstP = 0;
	for (int k = 0; k < 2000; ++k) {
		int v[14];
		for (int i = 0; i < 14; ++i) v[i] = base[i] + u(-spread[i], spread[i]);
		uint8_t cal[21];
		auto put16 = [&](int at, int x) { cal[at] = (uint8_t)(x & 0xFF); cal[at + 1] = (uint8_t)((x >> 8) & 0xFF); };
		auto put8 = [&](int at, int x) { cal[at] = (uint8_t)(int8_t)std::max(-128, std::min(127, x)); };
		put16(0, v[0]); put16(2, v[1]); put8(4, v[2]); put16(5, v[3]); put16(7, v[4]); put8(9, v[5]); put8(10, v[6]);
		put16(11, v[7]); put16(13, v[8]); put8(15, v[9]); put8(16, v[10]); put16(17, v[11]); put8(19, v[12]); put8(20, v[13]);
		const uint8_t osrP = (uint8_t)u(0, 5), osrT = (uint8_t)u(0, 2), iir = (uint8_t)u(0, 7);
		const uint32_t adcT = (uint32_t)u(5000000, 11000000), adcP = (uint32_t)u(0x480000, 0x700000);

		SimBmp390 a, b;
		for (SimBmp390* c : {&a, &b}) { c->setCalib(cal); c->adcT = adcT; c->adcP = adcP; c->powerOn(); }
		bmp3_data ref = {};
		double t = 0, p = 0;
		++cases;
		const bool okRef = boschRead(a, osrP, osrT, iir, &ref);
		const bool okDrv = driverRead(b, osrP, osrT, iir, &t, &p);
		if (!okRef || !okDrv) { std::printf("        case %d: Bosch %d, driver %d\n", k, okRef, okDrv); continue; }
		++both;
		if (t == ref.temperature) ++tSame;
		// Bosch's API leaves the pressure at 0 when the temperature was
		// clamped (it only compensates pressure after BMP3_OK); the driver
		// gives the pressure at the clamped temperature.
		if (ref.temperature == -40.0 || ref.temperature == 85.0) { ++tClamped; ++pClose; continue; }
		const double d = std::fabs(p - ref.pressure);
		if (d > worstP) worstP = d;
		if (d <= 0.001) ++pClose;
		if ((ref.pressure == 30000.0 || ref.pressure == 125000.0) && p == ref.pressure) ++clampedSame;
		if (k < 3) std::printf("        e.g. T %.4f / %.4f C, P %.4f / %.4f Pa (Bosch / driver)\n", ref.temperature, t, ref.pressure, p);
		if (a.triggers.size() != 1 || b.triggers.size() != 1 || a.triggers[0].osr != b.triggers[0].osr
			|| a.triggers[0].pwr != b.triggers[0].pwr || (a.triggers[0].config & 0x0E) != (b.triggers[0].config & 0x0E)) {
			std::printf("        case %d: Bosch PWR %02X OSR %02X CONFIG %02X, driver %02X %02X %02X\n", k,
				a.triggers.empty() ? 0 : a.triggers[0].pwr, a.triggers.empty() ? 0 : a.triggers[0].osr, a.triggers.empty() ? 0 : a.triggers[0].config,
				b.triggers.empty() ? 0 : b.triggers[0].pwr, b.triggers.empty() ? 0 : b.triggers[0].osr, b.triggers.empty() ? 0 : b.triggers[0].config);
			--pClose;	// counts as a failure
		}
	}
	std::printf("        %d cases, %d read by both; worst pressure difference %.5f Pa; %d pressures clamped alike;\n"
		"        %d temperatures clamped (pressure not compared)\n", cases, both, worstP, clampedSame, tClamped);
	check(both == cases, "both read every case");
	check(tSame == both, "temperature identical");
	check(pClose == both, "pressure within 0.001 Pa, and the chip set up the same (PWR_CTRL, OSR, CONFIG)");

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
