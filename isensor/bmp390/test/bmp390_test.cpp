/*
 * bmp390_test.cpp
 *
 * Host test for bmp390<TTransport>. No hardware, HAL or RTOS needed.
 * IT is the itransport folder (iTransport/itransport):
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc -I. -Istub \
 *       -I$IT/inc -I<isensor>/inc bmp390_test.cpp \
 *       $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp -o bmp390_test
 *
 * The calibration is made up (typical-looking values); the raw readings
 * for 25 C and 101325 Pa were found by inverting Bosch's floating point
 * compensation, and bmp390_ref_test.cpp runs Bosch's BMP3 Sensor API
 * v2.0.6 itself on the same simulated chip.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xbmp390.h"	// pulls in bmp390.h. stub/cmsis_os2.h stands in for the RTOS
#include "Bmp390Loop.h"

using namespace BMP390;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

// T1 27504, T2 19000, T3 -7, P1 -1500, P2 -2700, P3 35, P4 0, P5 25000,
// P6 30000, P7 3, P8 -6, P9 16000, P10 3, P11 -55: made up.
static const uint8_t kCal[21] = {0x70,0x6B, 0x38,0x4A, 0xF9, 0x24,0xFA, 0x74,0xF5, 0x23, 0x00,
	0xA8,0x61, 0x30,0x75, 0x03, 0xFA, 0x80,0x3E, 0x03, 0xC9};
// Raw readings for 25 C and 101325 Pa with that calibration
static const uint32_t kAdcT = 8456659, kAdcP = 0x5F7ECC;

static void setup(SimBmp390& c, uint8_t chipId = BMP390_CHIP_ID) {
	c.chipId = chipId; c.setCalib(kCal);
	c.adcT = kAdcT; c.adcP = kAdcP;
	c.powerOn();
}

// ---- harness ----
static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// Runs main() once per ms, like a bare metal loop. Returns readings seen.
template <typename TSensor>
int run(TSensor& s, SimBmp390& chip, uint32_t start, uint32_t ms, uint32_t* firstAt = nullptr) {
	int readings = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		s.main(chip.now);
		if (s.newData()) {
			if (firstAt && readings == 0) *firstAt = chip.now;
			++readings;
		}
	}
	return readings;
}

// Bosch's recommendation for weather monitoring is 1x/1x without the
// filter; this is the "drone" style 8x/1x, IIR 3, once a second.
static bmp390_param_t params() {
	bmp390_param_t p = {};
	p.osr_pressure = bmp390_osr_8x;
	p.osr_temperature = bmp390_osr_1x;
	p.iir = bmp390_iir_3;
	p.period_ms = 1000;
	return p;
}

template <typename TTransport>
void normalRun(const char* name, uint8_t chipId) {
	std::printf("%s\n", name);
	SimBmp390 chip; setup(chip, chipId);
	bmp390<TTransport> sensor(params(), chip);
	double t = 0, p = 0;
	check(!sensor.GetTemperature(&t) && !sensor.GetPressure(&p) && std::isnan(t) && std::isnan(p)
		&& std::isnan(sensor.getPressure()) && std::isnan(sensor.getTemperature()), "NAN before the first reading");
	uint32_t firstAt = 0;
	const int n = run(sensor, chip, 0, 3500, &firstAt);
	sensor.GetTemperature(&t); sensor.GetPressure(&p);
	std::printf("        T = %.4f C  P = %.3f Pa   (%d readings in 3.5 s, the first at %u ms)\n", t, p, n, (unsigned)firstAt);
	check(std::fabs(t - 25.0) < 0.001 && std::fabs(p - 101325.0) < 0.05, "25.000 C and 101325.0 Pa");
	const Barometer& b = sensor; const Thermometer& th = sensor;
	check(b.getPressure() == (float)p && th.getTemperature() == (float)t, "the same through Barometer and Thermometer");
	check(sensor.variant() == (bmp390_variant_t)chipId, "variant read");
	check(n == 4 && firstAt < 100, "first reading at once, then one a second");
	check(chip.resets == 1, "one soft reset");
	const SimBmp390::Trigger t0 = chip.triggers.empty() ? SimBmp390::Trigger{0, 0, 0, 0} : chip.triggers[0];
	check(t0.pwr == 0x13 && t0.osr == 0x03 && t0.config == 0x04, "PWR_CTRL 0x13 (both, forced), OSR 0x03 (P 8x, T 1x), CONFIG 0x04 (IIR 3)");
	check(chip.writesWhileMeasuring == 0 && chip.ignoredWhileDeaf == 0, "nothing written while measuring, nothing sent while it resets");
	check(sensor.measurementMs() == 19, "measurement time 18.939 ms (Bosch's formula), rounded up");
	check(chip.count(0x1D) == 0, "ODR never written (forced mode only)");
}

int main() {
	normalRun<MockBus>("bmp390<MockBus>: bare ISensorTransport, asynchronous", BMP390_CHIP_ID);
	normalRun<LoopI2C>("bmp390<LoopI2C>: itransport's I2CTransport", BMP390_CHIP_ID);
	normalRun<LoopI2C>("BMP388 over I2C", BMP388_CHIP_ID);

	std::printf("compensation\n");
	{
		const bmp390_calib_t c = bmp390_parse_calib(kCal);
		check(c.par_t1 == 27504.0 * 256 && c.par_p1 == (-1500.0 - 16384) / 1048576.0 && c.par_p5 == 200000.0
			&& c.par_p11 == -55.0 / 36893488147419103232.0, "calibration quantized as Bosch's parse_calib_data()");
		check(bmp390_compensate_temperature(c, 0) == -40.0 && bmp390_compensate_temperature(c, 0xFFFFFF) == 85.0,
			"temperature held to -40..85 C");
		check(bmp390_compensate_pressure(c, 25.0, 0x400000) == 125000.0 && bmp390_compensate_pressure(c, 25.0, 0xFFFFFF) == 30000.0,
			"pressure held to 30000..125000 Pa");
		const double colder = bmp390_compensate_pressure(c, bmp390_compensate_temperature(c, 6476345), kAdcP);
		check(colder < 101325.0 - 5000 && colder > 30000, "the temperature terms reach the pressure");
		check(bmp390_measurement_us(bmp390_osr_1x, bmp390_osr_1x) == 4939 && bmp390_measurement_us(bmp390_osr_32x, bmp390_osr_2x) == 68939,
			"measurement times: 4939 us at 1x/1x, 68939 us at 32x/2x");
	}

	std::printf("oversampling and filter limits\n");
	{
		SimBmp390 chip; setup(chip);
		bmp390_param_t p = params(); p.osr_pressure = (bmp390_osr_t)7; p.osr_temperature = bmp390_osr_2x; p.iir = bmp390_iir_127;
		bmp390<LoopI2C> sensor(p, chip);
		run(sensor, chip, 0, 300);
		const SimBmp390::Trigger t0 = chip.triggers.empty() ? SimBmp390::Trigger{0, 0, 0, 0} : chip.triggers[0];
		check(t0.osr == 0x0D && t0.config == 0x0E, "7 held to 32x (OSR 0x0D with T 2x); IIR 127 is CONFIG 0x0E");
		check(sensor.measurementMs() == 69, "measurement time 69 ms");
	}

	std::printf("a measurement that takes longer than expected\n");
	{
		SimBmp390 chip; setup(chip); chip.extraUs = 7000;
		bmp390<LoopI2C> sensor(params(), chip);
		check(run(sensor, chip, 0, 2500) == 3, "polls the status until both data-ready bits are set");
	}

	std::printf("startMeasurement(): a reading ahead of the period\n");
	{
		SimBmp390 chip; setup(chip);
		bmp390<LoopI2C> sensor(params(), chip);
		run(sensor, chip, 0, 500);
		const size_t before = chip.triggers.size();
		sensor.startMeasurement();
		check(run(sensor, chip, 500, 150) == 1 && chip.triggers.size() == before + 1, "taken up within 150 ms instead of waiting out the period");
	}

	std::printf("device absent, then plugged in\n");
	{
		SimBmp390 chip; setup(chip); chip.present = false;
		bmp390<LoopI2C> sensor(params(), chip);
		check(run(sensor, chip, 0, 2000) == 0, "no readings while absent");
		chip.present = true;
		check(run(sensor, chip, 2000, 2000) >= 1, "recovers by itself once the device answers");
	}

	std::printf("wrong chip at the address\n");
	{
		SimBmp390 chip; setup(chip, 0x58);	// a BMP280
		bmp390<MockBus> sensor(params(), chip);
		check(run(sensor, chip, 0, 3000) == 0 && chip.resets == 0 && chip.writes.empty(), "no readings, and nothing is ever written to it");
	}

	std::printf("cmd_rdy never set\n");
	{
		SimBmp390 chip; chip.cmdNotReady = true; setup(chip);
		bmp390<MockBus> sensor(params(), chip);
		check(run(sensor, chip, 0, 1000) == 0 && chip.resets == 0,
			"never reset, keeps waiting for it");
		check(chip.writes.empty(), "nothing written");
	}

	std::printf("reset reports a command error\n");
	{
		SimBmp390 chip; chip.cmdErrOnReset = true; setup(chip);
		bmp390<MockBus> sensor(params(), chip);
		check(run(sensor, chip, 0, 1000) == 0 && chip.resets >= 2 && chip.triggers.empty(), "fails, not configured, tries again");
		chip.cmdErrOnReset = false;
		check(run(sensor, chip, 1000, 1500) >= 1, "reads once the reset is taken");
	}

	std::printf("measurement that never finishes\n");
	{
		SimBmp390 chip; setup(chip);
		bmp390<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 500);
		chip.neverDone = true;
		check(run(sensor, chip, 500, 3000) == 0, "no reading reported");
		double t = 0, p = 0;
		check(!sensor.GetTemperature(&t) && !sensor.GetPressure(&p) && chip.resets >= 2, "times out, marks the readings NAN and starts again");
		chip.neverDone = false;
		check(run(sensor, chip, 3500, 3000) >= 1, "reads again once measurements finish");
	}

	std::printf("transfer that never completes\n");
	{
		SimBmp390 chip; setup(chip);
		bmp390<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		chip.stuck = true;
		run(sensor, chip, 300, 2000);
		check(sensor.state() == bmp390_error_state, "gives up after the bus timeout (MockBus)");
		chip.stuck = false;
		check(run(sensor, chip, 2300, 3000) >= 1, "recovers when the bus comes back");
	}
	{
		SimBmp390 chip; setup(chip);
		bmp390<LoopI2C> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		chip.stuck = true;
		check(run(sensor, chip, 300, 2000) == 0, "no readings while the I2CTransport's transfer hangs");
		chip.stuck = false;
		run(sensor, chip, 2300, 50);
		BusTransport::onTransferComplete(&g_i2cBus, true);	// the HAL's error interrupt, at last
		check(run(sensor, chip, 2350, 3000) >= 1, "recovers when the bus comes back (LoopI2C)");
	}

	std::printf("transport that cannot start a transfer\n");
	{
		SimBmp390 chip; setup(chip);
		bmp390<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		const size_t before = chip.writes.size();
		chip.refuse = true;
		check(run(sensor, chip, 300, 2500) == 0 && chip.writes.size() == before, "nothing reaches the bus");
		chip.refuse = false;
		check(run(sensor, chip, 2800, 3000) >= 1, "recovers when the bus is free");
	}

	std::printf("tick counter rollover\n");
	{
		SimBmp390 chip; setup(chip);
		const uint32_t start = 0xFFFFFFFFu - 2500;	// wraps 2.5 s into the run
		chip.now = start; chip.powerOn();
		bmp390<LoopI2C> sensor(params(), chip);
		const int n = run(sensor, chip, start, 6000);
		std::printf("        %d readings\n", n);
		check(n == 6, "readings keep their rhythm across the wrap");
	}

	std::printf("xbmp390: sleep times under an OS\n");
	{
		SimBmp390 chip; setup(chip);
		xbmp390<MockBus> sensor(params(), chip);
		// Like a thread: main(), then advance the clock by however long
		// main() slept, plus the one tick the loop gives up every cycle.
		uint32_t now = 0; int calls = 0, readings = 0; uint32_t longest = 0;
		g_delays.clear();
		while (now < 10000) {
			chip.now = now; g_slept = 0;
			sensor.main(now); ++calls;
			if (sensor.newData()) ++readings;
			now += g_slept + 1;
		}
		for (uint32_t d : g_delays) if (d > longest) longest = d;
		bool measured = false;
		for (uint32_t d : g_delays) if (d >= 17 && d <= 19) measured = true;
		std::printf("        %d readings in 10 s from %d calls to main(), longest sleep %u ms\n", readings, calls, (unsigned)longest);
		check(readings >= 10, "still measures on schedule");
		check(longest == 100 && measured, "sleeps through each measurement in one go (19 ms), never more than 100 ms");
		check(calls < 400, "wakes only when there is something to do");
	}

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
