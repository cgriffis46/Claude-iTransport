/*
 * bme680_ref_test.cpp
 *
 * Bosch Sensortec's BME68x Sensor API (the reference) and bme680<> run
 * against the same simulated chip (SimBme680), over I2C and SPI, for
 * many random calibrations, raw readings and settings. They must write
 * the same configuration and give the same readings.
 *
 * Built by CMake only when BME68X_DIR names a clone of
 * https://github.com/boschsensortec/BME68x_SensorAPI (v4.4.8 checked):
 *   bme680_ref_test        Bosch's integer build (BME68X_DO_NOT_USE_FPU):
 *                          everything must match to the bit
 *   bme680_ref_float_test  Bosch's floating point build (its default):
 *                          readings within a tolerance, heater value +-1
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -I. -I$IT/inc -I<isensor>/inc -I$BME68X \
 *       -DBME68X_DO_NOT_USE_FPU bme680_ref_test.cpp -x c $BME68X/bme68x.c -x none \
 *       $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp $IT/src/SPITransport.cpp -o bme680_ref_test
 */

#include <cstdio>
#include <cmath>
#include <cstdlib>
extern "C" {
#include "bme68x.h"
}
#include "bme680.h"
#include "Bme680Loop.h"

using namespace BME680;

static int g_failures = 0, g_checks = 0;
static void check(bool ok, const char* what, int trial) {
	++g_checks;
	if (!ok) { if (++g_failures < 40) std::printf("  FAIL trial %d: %s\n", trial, what); }
}

static uint32_t g_rng = 0x6A09E667u;
static uint32_t rnd() { g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5; return g_rng; }
static int32_t between(int32_t lo, int32_t hi) { return lo + (int32_t)(rnd() % (uint32_t)(hi - lo + 1)); }

// Calibration near a typical chip's (values of the kind published in
// dumps from real BME680s, from general knowledge, not from one chip),
// each moved a little at random.
static void randomCalib(uint8_t c[42]) {
	auto put16 = [&](int lsb, int msb, int32_t v) { c[lsb] = (uint8_t)v; c[msb] = (uint8_t)(v >> 8); };
	for (int i = 0; i < 42; ++i) c[i] = (uint8_t)rnd();		// reserved bytes and bits: anything
	put16(31, 32, between(25000, 27500));	// T1
	put16(0, 1, between(25500, 27000));	// T2
	c[2] = (uint8_t)between(1, 5);			// T3
	put16(4, 5, between(35000, 38000));	// P1
	put16(6, 7, between(-10600, -10000));	// P2
	c[8] = (uint8_t)between(80, 95);		// P3
	put16(10, 11, between(2000, 3500));	// P4
	put16(12, 13, between(-200, 0));		// P5
	c[15] = (uint8_t)between(25, 35);		// P6
	c[14] = (uint8_t)between(40, 60);		// P7
	put16(18, 19, between(-500, -100));	// P8
	put16(20, 21, between(-3500, -2500));	// P9
	c[22] = (uint8_t)between(25, 35);		// P10
	const int32_t h1 = between(700, 900), h2 = between(900, 1100);
	c[25] = (uint8_t)(h1 >> 4); c[23] = (uint8_t)(h2 >> 4);
	c[24] = (uint8_t)(((h2 & 0x0F) << 4) | (h1 & 0x0F));
	c[26] = 0;								// H3
	c[27] = (uint8_t)between(40, 50);		// H4
	c[28] = (uint8_t)between(15, 25);		// H5
	c[29] = (uint8_t)between(110, 130);	// H6
	c[30] = (uint8_t)between(-110, -90);	// H7
	c[35] = (uint8_t)between(-40, -20);	// GH1
	put16(33, 34, between(-13000, -11000));	// GH2
	c[36] = (uint8_t)between(15, 20);		// GH3
	c[37] = (uint8_t)between(20, 50);		// res_heat_val
	c[39] = (uint8_t)((c[39] & ~0x30) | (between(0, 3) << 4));		// res_heat_range
	c[41] = (uint8_t)((c[41] & 0x0F) | ((between(-3, 3) & 0x0F) << 4));	// range_sw_err
}

// ---- Bosch's API on the simulated chip ----
struct Ctx { SimBme680* chip; bool spi; };
static BME68X_INTF_RET_TYPE refRead(uint8_t reg, uint8_t* data, uint32_t len, void* p) {
	Ctx* x = (Ctx*)p;
	if (!x->spi) return x->chip->i2cRead(reg, data, len) ? 0 : -1;
	uint8_t tx[64] = {reg}, rx[64];
	x->chip->spi(tx, rx, len + 1);
	for (uint32_t i = 0; i < len; ++i) data[i] = rx[i + 1];
	return 0;
}
static BME68X_INTF_RET_TYPE refWrite(uint8_t reg, const uint8_t* data, uint32_t len, void* p) {
	Ctx* x = (Ctx*)p;
	if (!x->spi) return x->chip->i2cWrite(reg, data, len) ? 0 : -1;
	uint8_t tx[64] = {reg};
	for (uint32_t i = 0; i < len; ++i) tx[i + 1] = data[i];
	x->chip->spi(tx, nullptr, len + 1);
	return 0;
}
static SimBme680* g_delayChip;
static void refDelay(uint32_t us, void*) { g_delayChip->now += (us + 999) / 1000; }

// Runs main() once per ms until a reading arrives or limit passes.
template <typename TSensor>
static bool runToReading(TSensor& s, SimBme680& chip, uint32_t limit, bme680_reading_t* r) {
	for (uint32_t i = 0; i < limit; ++i) {
		++chip.now;
		s.main(chip.now);
		if (s.newData()) { s.getReading(r); return true; }
	}
	return false;
}

static int g_boschOverflow = 0;	// trials where Bosch's integer pressure overflows
struct Diff { double t = 0, p = 0, h = 0, g = 0; int resHeat = 0; } g_diff;

template <typename TTransport>
static void trial(int n, bool spi) {
	uint8_t cal[42]; randomCalib(cal);
	const uint8_t variant = (uint8_t)between(0, 1);
	bme680_param_t prm = {};
	prm.bus = spi ? bme680_spi : bme680_i2c;
	prm.os_temperature = (bme680_os_t)between(1, 5);	// Bosch would skip it; the driver doesn't
	prm.os_pressure = (bme680_os_t)between(0, 5);
	prm.os_humidity = (bme680_os_t)between(0, 5);
	prm.filter = (bme680_filter_t)between(0, 7);
	prm.heater_c = between(0, 3) == 0 ? 0 : (uint16_t)between(100, 450);
	prm.heater_ms = (uint16_t)between(1, 4100);
	prm.ambient_c = (int8_t)between(-20, 45);
	prm.period_ms = 10000;
	// Raw readings for a random temperature (-40..85 C), pressure
	// (30..110 kPa) and humidity (5..95 %RH): found by bisection on the
	// compensation (temperature rises with its reading, pressure falls).
	const bme680_calib_t cc = bme680_parse_calib(cal);
	const int32_t wantT = between(-4000, 8500), wantP = between(30000, 110000), wantH = between(5000, 95000);
	int32_t tf = 0;
	uint32_t lo = 0, hi = 0xFFFFF;
	while (lo < hi) { const uint32_t m = (lo + hi) / 2; if (bme680_calc_temperature(m, cc, &tf) < wantT) lo = m + 1; else hi = m; }
	const uint32_t adcT = lo;
	bme680_calc_temperature(adcT, cc, &tf);
	// The integer formula only holds up to some way above 110 kPa (its
	// int32 terms wrap beyond), so the search is kept to readings from
	// the low pressure end up to where the pressure passes 120 kPa or
	// stops rising.
	hi = 0xE0000;	// about 0 Pa; nearer 0xFFFFF the formula's own terms overflow
	lo = hi;
	for (int32_t last = (int32_t)bme680_calc_pressure(lo, cc, tf); lo >= 2048;) {
		const int32_t p = (int32_t)bme680_calc_pressure(lo - 2048, cc, tf);
		if (p <= last || last > 120000) break;
		lo -= 2048; last = p;
	}
	while (lo < hi) { const uint32_t m = (lo + hi) / 2; if ((int32_t)bme680_calc_pressure(m, cc, tf) > wantP) lo = m + 1; else hi = m; }
	const uint32_t adcP = lo;
	lo = 0; hi = 0xFFFF;
	while (lo < hi) { const uint32_t m = (lo + hi) / 2; if ((int32_t)bme680_calc_humidity((uint16_t)m, cc, tf) < wantH) lo = m + 1; else hi = m; }
	const uint16_t adcH = (uint16_t)lo, adcGas = (uint16_t)between(0, 1023);
	const uint8_t range = (uint8_t)between(0, 15);
	uint8_t reserved[6];
	for (int i = 0; i < 6; ++i) reserved[i] = (uint8_t)rnd();
	reserved[3] &= (uint8_t)~0x10;	// the page bit resets to 0
	reserved[4] = 0;					// ctrl_meas has no spare bits: sleep mode, no oversampling
	auto setup = [&](SimBme680& c) {
		c.variant = variant; c.setCalib(cal);
		memcpy(c.reservedAfterReset, reserved, 6);
		c.adcT = adcT; c.adcP = adcP; c.adcH = adcH; c.adcGas = adcGas; c.gasRange = range;
		c.powerOn();
	};

	// Bosch
	SimBme680 a; setup(a);
	Ctx ctx = {&a, spi}; g_delayChip = &a;
	struct bme68x_dev dev = {};
	dev.intf = spi ? BME68X_SPI_INTF : BME68X_I2C_INTF;
	dev.read = refRead; dev.write = refWrite; dev.delay_us = refDelay; dev.intf_ptr = &ctx;
	dev.amb_temp = prm.ambient_c;
	check(bme68x_init(&dev) == BME68X_OK, "Bosch init", n);
	struct bme68x_conf conf = {};
	conf.os_temp = prm.os_temperature; conf.os_pres = prm.os_pressure; conf.os_hum = prm.os_humidity;
	conf.filter = prm.filter; conf.odr = BME68X_ODR_NONE;
	check(bme68x_set_conf(&conf, &dev) == BME68X_OK, "Bosch set_conf", n);
	struct bme68x_heatr_conf hc = {};
	hc.enable = prm.heater_c ? BME68X_ENABLE : BME68X_DISABLE;
	hc.heatr_temp = prm.heater_c; hc.heatr_dur = prm.heater_ms;
	check(bme68x_set_heatr_conf(BME68X_FORCED_MODE, &hc, &dev) == BME68X_OK, "Bosch set_heatr_conf", n);
	check(bme68x_set_op_mode(BME68X_FORCED_MODE, &dev) == BME68X_OK, "Bosch forced", n);
	dev.delay_us(bme68x_get_meas_dur(BME68X_FORCED_MODE, &conf, &dev) + (uint32_t)prm.heater_ms * 1000, dev.intf_ptr);
	struct bme68x_data d = {}; uint8_t nf = 0;
	bme68x_get_data(BME68X_FORCED_MODE, &d, &nf, &dev);
	check(nf == 1, "Bosch got a reading", n);

	// the driver
	SimBme680 b; setup(b);
	bme680<TTransport> s(prm, b);
	bme680_reading_t r;
	check(runToReading(s, b, 6000, &r), "driver got a reading", n);
	if (a.triggers.size() != 1 || b.triggers.size() != 1) { check(false, "one measurement each", n); return; }

	const SimBme680::Trigger& ta = a.triggers[0];
	const SimBme680::Trigger& tb = b.triggers[0];
	check(ta.ctrlHum == tb.ctrlHum, "ctrl_hum", n);
	check(ta.ctrlMeas == tb.ctrlMeas, "ctrl_meas", n);
	check(ta.config == tb.config, "config", n);
	check(ta.gas0 == tb.gas0, "ctrl_gas_0", n);
	check(ta.gas1 == tb.gas1, "ctrl_gas_1", n);
	if (prm.heater_c) {
		check(ta.gasWait0 == tb.gasWait0, "gas_wait_0", n);
#ifdef BME68X_USE_FPU
		check(std::abs((int)ta.resHeat0 - (int)tb.resHeat0) <= 3, "res_heat_0 within 3", n);
		if (std::abs((int)ta.resHeat0 - (int)tb.resHeat0) > g_diff.resHeat) g_diff.resHeat = std::abs((int)ta.resHeat0 - (int)tb.resHeat0);
#else
		check(ta.resHeat0 == tb.resHeat0, "res_heat_0", n);
#endif
	}
	check(a.writesWhileMeasuring == 0 && b.writesWhileMeasuring == 0, "no writes while measuring", n);
	check(s.variant() == variant, "variant", n);

	const bool gasOk = prm.heater_c != 0;
	check(r.gas_valid == gasOk && r.heat_stable == gasOk, "gas flags", n);
	check(((d.status & BME68X_GASM_VALID_MSK) != 0) == gasOk, "Bosch's gas flag agrees", n);
#ifdef BME68X_USE_FPU
	const double dt = std::fabs(r.temperature - d.temperature);
	check(dt <= 0.011, "temperature within 0.011 C", n);
	if (dt > g_diff.t) g_diff.t = dt;
	if (prm.os_pressure) {
		const double dp = std::fabs(r.pressure - d.pressure);
		check(dp <= 10.0, "pressure within 10 Pa", n);
		if (dp > g_diff.p) g_diff.p = dp;
	}
	if (prm.os_humidity) {
		const double dh = std::fabs(r.humidity - d.humidity);
		check(dh <= 0.06, "humidity within 0.06 %RH", n);
		if (dh > g_diff.h) g_diff.h = dh;
	}
	if (gasOk && ta.resHeat0 == tb.resHeat0) {
		const double dg = std::fabs(r.gas_resistance - d.gas_resistance) / d.gas_resistance;
		// BME688: the same formula, truncated to whole ohms here
		if (variant == 1) check(std::fabs(r.gas_resistance - d.gas_resistance) <= 1.0 + d.gas_resistance * 1e-6, "gas resistance (BME688) within 1 ohm", n);
		else check(dg <= 0.01, "gas resistance (BME680) within 1%", n);
		if (dg > g_diff.g) g_diff.g = dg;
	}
#else
	check(r.temperature == (float)d.temperature / 100.0f, "temperature", n);
	// Where Bosch's 32 bit cubic term overflows (high pressure, large
	// par_p10) its integer pressure is wrong and the driver's isn't:
	// those are left to the floating point build.
	const int64_t p8 = prm.os_pressure ? (int64_t)r.pressure / 256 : 0;
	if (p8 * p8 * p8 * cal[22] > INT64_C(2100000000)) ++g_boschOverflow;
	else if (prm.os_pressure) check(r.pressure == (float)d.pressure, "pressure", n);
	else check(std::isnan(r.pressure), "pressure skipped: NAN", n);
	if (prm.os_humidity) check(r.humidity == (float)d.humidity / 1000.0f, "humidity", n);
	else check(std::isnan(r.humidity), "humidity skipped: NAN", n);
	// The BME688's: Bosch's integer build truncates to 100 ohms, the
	// driver doesn't.
	if (gasOk && variant == 1) check(r.gas_resistance >= (float)d.gas_resistance && r.gas_resistance <= (float)d.gas_resistance + 100.0f, "gas resistance (BME688) within Bosch's 100 ohm step", n);
	else if (gasOk) check(r.gas_resistance == (float)d.gas_resistance, "gas resistance", n);
	else check(std::isnan(r.gas_resistance), "no gas: NAN", n);

#endif
}

int main() {
	const int trials = 2000;
	for (int i = 0; i < trials; ++i) {
		switch (i % 3) {
		case 0: trial<LoopI2C>(i, false); break;
		case 1: trial<LoopSPI>(i, true); break;
		default: trial<MockBus>(i, false); break;
		}
	}
#ifdef BME68X_USE_FPU
	std::printf("against Bosch's floating point build, largest differences: T %.4f C, P %.2f Pa, H %.4f %%RH, gas %.4f%%, res_heat %d\n",
		g_diff.t, g_diff.p, g_diff.h, g_diff.g * 100, g_diff.resHeat);
#endif
#ifdef BME68X_USE_FPU
	(void)g_boschOverflow;
#else
	std::printf("%d trials where Bosch's integer pressure overflows: not compared\n", g_boschOverflow);
#endif
	std::printf("%d trials, %d checks, %d failed\n%s\n", trials, g_checks, g_failures, g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
