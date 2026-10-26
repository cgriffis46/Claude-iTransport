/*
 * bme680_test.cpp
 *
 * Host test for bme680<TTransport>. No hardware, HAL or RTOS needed.
 * IT is the itransport folder (iTransport/itransport):
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -I. -Istub \
 *       -I$IT/inc -I<isensor>/inc bme680_test.cpp \
 *       $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp $IT/src/SPITransport.cpp -o bme680_test
 *
 * The expected readings and register values were printed by Bosch's
 * BME68x Sensor API v4.4.8 (integer build) for the calibration and raw
 * readings below, on the same simulated chip; bme680_ref_test.cpp
 * makes that comparison for random ones.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xbme680.h"	// pulls in bme680.h. stub/cmsis_os2.h stands in for the RTOS
#include "Bme680Loop.h"
#include "SeaLevelBarometer.h"

using namespace BME680;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

// A typical chip's calibration (T1 26161, P1 36528, H1 846, GH2 -12087,
// res_heat_val 42, res_heat_range 1, range_sw_err -1 ...), made up.
static const uint8_t kCal[42] = {
	0x5A,0x66, 0x03, 0x00, 0xB0,0x8E, 0xE0,0xD7, 0x58, 0x00, 0x34,0x0A, 0x9C,0xFF, 0x2E, 0x1E, 0x00,0x00, 0x1A,0xFF, 0x5C,0xF4, 0x1E,	// 0x8A
	0x3F, 0x8E, 0x34, 0x00, 0x2D, 0x14, 0x78, 0x9C, 0x31,0x66, 0xC9,0xD0, 0xE3, 0x12,	// 0xE1
	0x2A, 0x00, 0x16, 0x00, 0xF0 };	// 0x00
// Raw readings for 23.45 C, 100000 Pa, 45.003 %RH; gas 600 in range 5.
static const uint32_t kAdcT = 493632, kAdcP = 422682;
static const uint16_t kAdcH = 22338, kAdcGas = 600;
static const uint8_t kGasRange = 5;
// Bosch's results for them.
static const float kGasBme680 = 232764.0f;	// calc_gas_resistance_low
static const float kGasBme688 = 1878899.0f;	// calc_gas_resistance_high's floating point build (its integer one: 1878800)

static void setup(SimBme680& c, uint8_t variant = 0) {
	c.variant = variant; c.setCalib(kCal);
	c.adcT = kAdcT; c.adcP = kAdcP; c.adcH = kAdcH; c.adcGas = kAdcGas; c.gasRange = kGasRange;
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
int run(TSensor& s, SimBme680& chip, uint32_t start, uint32_t ms, bme680_reading_t* last = nullptr, uint32_t* firstAt = nullptr) {
	int readings = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		s.main(chip.now);
		if (s.newData()) {
			bme680_reading_t r; s.getReading(&r);
			if (last) *last = r;
			if (firstAt && readings == 0) *firstAt = chip.now;
			++readings;
		}
	}
	return readings;
}

// Bosch's forced mode example's settings, with a 320 C / 150 ms heater.
static bme680_param_t params(bme680_bus_t bus = bme680_i2c) {
	bme680_param_t p = {};
	p.bus = bus;
	p.os_temperature = bme680_os_2x;
	p.os_pressure = bme680_os_4x;
	p.os_humidity = bme680_os_1x;
	p.filter = bme680_filter_3;
	p.heater_c = 320;
	p.heater_ms = 150;
	p.ambient_c = 25;
	p.period_ms = 1000;
	return p;
}

static bool isnanAll(const bme680_reading_t& r) {
	return std::isnan(r.temperature) && std::isnan(r.pressure) && std::isnan(r.humidity) && std::isnan(r.gas_resistance);
}

template <typename TTransport>
void normalRun(const char* name, bme680_bus_t bus, uint8_t variant) {
	std::printf("%s\n", name);
	SimBme680 chip; setup(chip, variant);
	bme680<TTransport> sensor(params(bus), chip);
	bme680_reading_t r; sensor.getReading(&r);
	check(isnanAll(r) && !r.gas_valid && !r.heat_stable, "NAN before the first reading");
	uint32_t firstAt = 0;
	const int n = run(sensor, chip, 0, 3500, &r, &firstAt);
	std::printf("        T = %.2f C  P = %.0f Pa  H = %.3f %%RH  gas = %.0f ohm   (%d readings in 3.5 s, the first at %u ms)\n",
		r.temperature, r.pressure, r.humidity, r.gas_resistance, n, (unsigned)firstAt);
	check(r.temperature == 23.45f && r.pressure == 100000.0f && r.humidity == 45.003f, "23.45 C, 100000 Pa, 45.003 %RH, as Bosch's API gives");
	check(r.gas_resistance == (variant ? kGasBme688 : kGasBme680) && r.gas_valid && r.heat_stable,
		variant ? "gas 1878899 ohm (BME688 formula), valid and stable" : "gas 232764 ohm (BME680 formula), valid and stable");
	check(sensor.variant() == (variant ? bme680_variant_bme688 : bme680_variant_bme680), "variant read");
	check(n == 4 && firstAt < 250, "first reading at once, then one a second");
	check(chip.resets == 1, "one soft reset");
	const SimBme680::Trigger& t = chip.triggers.empty() ? SimBme680::Trigger() : chip.triggers[0];
	check(t.ctrlHum == 0x01 && t.ctrlMeas == 0x4D && t.config == 0x08,
		"ctrl_hum 0x01, ctrl_meas 0x4D (T 2x, P 4x, forced), config 0x08 (filter 3)");
	check(t.resHeat0 == 0x73 && t.gasWait0 == 0x65, "res_heat_0 0x73 and gas_wait_0 0x65 (148 ms), as Bosch's API writes");
	check(t.gas0 == 0x00 && t.gas1 == (variant ? 0xA0 : 0x90), variant ? "heater on, ctrl_gas_1 0xA0 (run_gas 2)" : "heater on, ctrl_gas_1 0x90 (run_gas 1)");
	check(chip.writesWhileMeasuring == 0, "nothing written while measuring");
	check(sensor.measurementMs() == 20 + 148, "measurement time 19.034 ms (Bosch's formula), rounded up, plus 148 ms heater");
}

int main() {
	normalRun<MockBus>("bme680<MockBus>: bare ISensorTransport, asynchronous", bme680_i2c, 0);
	normalRun<LoopI2C>("bme680<LoopI2C>: itransport's I2CTransport", bme680_i2c, 0);
	normalRun<LoopSPI>("bme680<LoopSPI>: itransport's SPITransport, register pages", bme680_spi, 0);
	normalRun<LoopI2C>("BME688 over I2C", bme680_i2c, 1);
	normalRun<LoopSPI>("BME688 over SPI", bme680_spi, 1);

	std::printf("SPI pages\n");
	{
		SimBme680 chip; setup(chip);
		bme680<LoopSPI> sensor(params(bme680_spi), chip);
		run(sensor, chip, 0, 300);
		const int startup = chip.pageWrites;
		std::printf("        %d page changes to start\n", startup);
		// ID (high page), reset; after it, ID, variant and calibration
		// 1 and 2 (high), calibration 3 and everything after it (low).
		check(startup == 3, "high page for the ID and reset, high again after the reset, low for the rest");
		check((chip.reg[0x73] & 0x10) != 0, "left in the low page");
		run(sensor, chip, 300, 3000);
		check(chip.pageWrites == startup, "no page changes between measurements");
	}

	std::printf("spare bits kept\n");
	{
		SimBme680 chip;
		const uint8_t spare[6] = {0xF7, 0x40, 0xC8, 0x00, 0x00, 0x02};	// 0x70..0x75 after a reset, all outside the driver's fields
		memcpy(chip.reservedAfterReset, spare, 6);
		setup(chip);
		bme680<LoopI2C> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		const SimBme680::Trigger& t = chip.triggers.empty() ? SimBme680::Trigger() : chip.triggers[0];
		check(t.gas0 == 0xF7 && t.gas1 == 0xD0 && t.ctrlHum == 0xC9 && t.config == 0x0A,
			"ctrl_gas_0, ctrl_gas_1, ctrl_hum and config keep the bits the driver doesn't set");
	}

	std::printf("no gas measurement\n");
	{
		SimBme680 chip; setup(chip);
		bme680_param_t p = params(); p.heater_c = 0;
		bme680<LoopI2C> sensor(p, chip);
		bme680_reading_t r; run(sensor, chip, 0, 1500, &r);
		const SimBme680::Trigger& t = chip.triggers.empty() ? SimBme680::Trigger() : chip.triggers[0];
		check(t.gas0 == 0x08 && t.gas1 == 0x80, "heater off (ctrl_gas_0 0x08), run_gas 0");
		check(chip.count(0x5A) == 0 && chip.count(0x64) == 0, "heater set-point not written");
		check(std::isnan(r.gas_resistance) && !r.gas_valid && r.temperature == 23.45f, "gas NAN, the rest read");
		check(sensor.measurementMs() == 20, "measurement time without the heater");
	}

	std::printf("heater not stable\n");
	{
		SimBme680 chip; setup(chip); chip.heaterStable = false;
		bme680<LoopI2C> sensor(params(), chip);
		bme680_reading_t r; run(sensor, chip, 0, 1500, &r);
		check(std::isnan(r.gas_resistance) && r.gas_valid && !r.heat_stable, "gas NAN, gas_valid set, heat_stable clear");
		check(r.temperature == 23.45f, "the rest read");
	}

	std::printf("pressure and humidity skipped, temperature raised to 1x\n");
	{
		SimBme680 chip; setup(chip);
		bme680_param_t p = params(); p.os_temperature = bme680_os_skip; p.os_pressure = bme680_os_skip; p.os_humidity = bme680_os_skip;
		bme680<LoopI2C> sensor(p, chip);
		bme680_reading_t r; run(sensor, chip, 0, 1500, &r);
		const SimBme680::Trigger& t = chip.triggers.empty() ? SimBme680::Trigger() : chip.triggers[0];
		check(t.ctrlMeas == 0x21 && t.ctrlHum == 0x00, "ctrl_meas 0x21 (T 1x, P skipped, forced), ctrl_hum 0");
		check(std::isnan(r.pressure) && std::isnan(r.humidity) && r.temperature == 23.45f, "pressure and humidity NAN, temperature read");
	}

	std::printf("heater limits\n");
	{
		SimBme680 chip; setup(chip);
		bme680_param_t p = params(); p.heater_c = 500; p.heater_ms = 10000;
		bme680<LoopI2C> sensor(p, chip);
		run(sensor, chip, 0, 5000);
		bme680_param_t q = params(); q.heater_c = 400;
		SimBme680 chip2; setup(chip2);
		bme680<LoopI2C> sensor2(q, chip2);
		run(sensor2, chip2, 0, 500);
		check(!chip.triggers.empty() && !chip2.triggers.empty() && chip.triggers[0].resHeat0 == chip2.triggers[0].resHeat0,
			"500 C is held to 400 C, as Bosch's API does");
		check(!chip.triggers.empty() && chip.triggers[0].gasWait0 == 0xFF && sensor.measurementMs() == 20 + 4032,
			"10 s is held to 4032 ms (gas_wait 0xFF)");
	}

	std::printf("a measurement that takes longer than expected\n");
	{
		SimBme680 chip; setup(chip); chip.extraMs = 30;
		bme680<LoopI2C> sensor(params(), chip);
		bme680_reading_t r;
		check(run(sensor, chip, 0, 2500, &r) == 3 && r.temperature == 23.45f, "polls field 0 until new_data is set");
	}

	std::printf("startMeasurement(): a reading ahead of the period\n");
	{
		SimBme680 chip; setup(chip);
		bme680<LoopI2C> sensor(params(), chip);
		run(sensor, chip, 0, 500);						// the first reading, at once
		const size_t before = chip.triggers.size();
		sensor.startMeasurement();
		const int soon = run(sensor, chip, 500, 300);
		check(soon == 1 && chip.triggers.size() == before + 1, "taken up within 300 ms instead of waiting out the period");
	}

	std::printf("device absent, then plugged in\n");
	{
		SimBme680 chip; setup(chip); chip.present = false;
		bme680<LoopI2C> sensor(params(), chip);
		check(run(sensor, chip, 0, 2000) == 0, "no readings while absent");
		chip.present = true;
		check(run(sensor, chip, 2000, 3000) >= 1, "recovers by itself once the device answers");
	}

	std::printf("device absent on SPI (reads 0xFF)\n");
	{
		SimBme680 chip; setup(chip); chip.present = false;
		bme680<LoopSPI> sensor(params(bme680_spi), chip);
		check(run(sensor, chip, 0, 2000) == 0 && chip.resets == 0, "no readings, never reset");
		chip.present = true;
		check(run(sensor, chip, 2000, 3000) >= 1, "recovers once the device answers");
	}

	std::printf("wrong chip at the address\n");
	{
		SimBme680 chip; chip.chipId = 0x60; setup(chip);	// a BME280
		bme680<MockBus> sensor(params(), chip);
		check(run(sensor, chip, 0, 3000) == 0 && chip.resets == 0 && chip.writes.empty(), "no readings, and nothing is ever written to it");
	}

	std::printf("unknown variant\n");
	{
		SimBme680 chip; setup(chip, 0x02);
		bme680<MockBus> sensor(params(), chip);
		check(run(sensor, chip, 0, 3000) == 0 && chip.triggers.empty(), "not configured or measured");
	}

	std::printf("measurement that never finishes\n");
	{
		SimBme680 chip; setup(chip);
		bme680<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 500);
		chip.neverDone = true;
		check(run(sensor, chip, 500, 3000) == 0, "no reading reported");
		bme680_reading_t r; sensor.getReading(&r);
		check(isnanAll(r) && chip.resets >= 2, "times out, marks the readings NAN and starts again");
		chip.neverDone = false;
		check(run(sensor, chip, 3500, 3000) >= 1, "reads again once measurements finish");
	}

	std::printf("transfer that never completes\n");
	{
		SimBme680 chip; setup(chip);
		bme680<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		chip.stuck = true;
		run(sensor, chip, 300, 2000);
		check(sensor.state() == bme680_error_state, "gives up after the bus timeout");
		chip.stuck = false;
		check(run(sensor, chip, 2300, 3000) >= 1, "recovers when the bus comes back");
	}

	std::printf("transport that cannot start a transfer\n");
	{
		SimBme680 chip; setup(chip);
		bme680<MockBus> sensor(params(), chip);
		run(sensor, chip, 0, 300);
		const size_t before = chip.writes.size();
		chip.refuse = true;
		check(run(sensor, chip, 300, 2500) == 0 && chip.writes.size() == before, "nothing reaches the bus");
		chip.refuse = false;
		check(run(sensor, chip, 2800, 3000) >= 1, "recovers when the bus is free");
	}

	std::printf("tick counter rollover\n");
	{
		SimBme680 chip; setup(chip);
		const uint32_t start = 0xFFFFFFFFu - 2500;	// wraps 2.5 s into the run
		chip.now = start; chip.powerOn();
		bme680<LoopI2C> sensor(params(), chip);
		check(run(sensor, chip, start, 6000) == 6, "readings keep their rhythm across the wrap");
	}

	std::printf("xbme680: sleep times under an OS\n");
	{
		SimBme680 chip; setup(chip);
		xbme680<MockBus> sensor(params(), chip);
		// Like a thread: main(), then advance the clock by however long
		// main() slept, plus the one tick the loop gives up every cycle.
		uint32_t now = 0; int calls = 0, readings = 0; uint32_t longest = 0;
		g_delays.clear();
		while (now < 10000) {
			chip.now = now; g_slept = 0;
			sensor.main(now); ++calls;
			if (sensor.newData()) { bme680_reading_t r; sensor.getReading(&r); ++readings; }
			now += g_slept + 1;
		}
		int over100 = 0;
		for (uint32_t d : g_delays) { if (d > longest) longest = d; if (d > 100) ++over100; }
		std::printf("        %d readings in 10 s from %d calls to main(), longest sleep %u ms\n", readings, calls, (unsigned)longest);
		check(readings >= 10, "still measures on schedule");
		check(longest >= 160 && longest <= 168 && over100 <= readings,
			"sleeps through each measurement in one go (168 ms), never more than 100 ms otherwise");
		check(calls < 500, "wakes only when there is something to do");
	}

	std::printf("isensor's interfaces: Barometer, Thermometer, Hygrometer, Altimeter\n");
	{
		SimBme680 chip; setup(chip);
		bme680<LoopI2C> sensor(params(), chip);
		const Barometer& baro = sensor;
		const Thermometer& thermo = sensor;
		const Hygrometer& hygro = sensor;
		const Altimeter& alti = sensor;
		check(std::isnan(baro.getPressure()) && std::isnan(thermo.getTemperature()) && std::isnan(hygro.getHumidity())
			&& std::isnan(alti.getAltitude()), "NAN before the first reading");
		run(sensor, chip, 0, 20);
		while (!sensor.newData() && chip.now < 1000) sensor.main(++chip.now);
		check(sensor.newData(), "a reading");
		check(baro.getPressure() == 100000.0f && thermo.getTemperature() == 23.45f && hygro.getHumidity() == 45.003f,
			"100000 Pa, 23.45 C, 45.003 %RH, the same as getReading()");
		check(sensor.newData(), "they leave newData() alone");
		// h = 44330 (1 - (p / p0)^(1 / 5.255)), worked out here in double
		const double h0 = 44330.0 * (1.0 - std::pow(100000.0 / 101325.0, 1.0 / 5.255));
		std::printf("        altitude %.2f m from 101325 Pa (%.2f m in double)\n", alti.getAltitude(), h0);
		check(sensor.seaLevelPressure() == 101325.0f && std::fabs(alti.getAltitude() - h0) < 0.05,
			"altitude from the standard atmosphere's 101325 Pa until it is set");
		check(sensor.setSeaLevelPressure(100000.0f) && std::fabs(alti.getAltitude()) < 0.01,
			"0 m when the sea-level pressure is the pressure measured");
		check(!sensor.setSeaLevelPressure(0.0f) && !sensor.setSeaLevelPressure(-5.0f) && !sensor.setSeaLevelPressure(NAN)
			&& !sensor.setSeaLevelPressure(INFINITY) && sensor.seaLevelPressure() == 100000.0f,
			"0, negative, NAN and infinite sea-level pressures refused, the last one kept");

		// Wrapped in a SeaLevelBarometer at 110 m: its altimeter setting,
		// given back as the sea-level pressure, puts the altitude about
		// 2.5 m low (the setting's 0.3 hPa station correction).
		SeaLevelBarometer slb(sensor, 110.0f);
		const float qnh = slb.getPressure();
		check(sensor.setSeaLevelPressure(qnh), "the altimeter setting taken as the sea-level pressure");
		std::printf("        altimeter setting %.1f Pa at 110 m; altitude from it %.2f m\n", qnh, alti.getAltitude());
		check(std::fabs(qnh - baro::altimeterSettingPa(100000.0f, 110.0f)) < 0.01f && alti.getAltitude() > 107.0f && alti.getAltitude() < 110.0f,
			"a SeaLevelBarometer wraps it; the altitude from its setting is within 3 m below its elevation");

		chip.neverDone = true;
		run(sensor, chip, chip.now + 1, 1500);
		check(std::isnan(baro.getPressure()) && std::isnan(alti.getAltitude()) && std::isnan(slb.getPressure()),
			"NAN again after a failure, and through the SeaLevelBarometer");
	}

	std::printf("periods start to start, whatever the thread's lateness\n");
	{
		SimBme680 chip; setup(chip);
		xbme680<MockBus> sensor(params(), chip);
		// Every sleep overruns by a tick, as the L432KC bring-up's thread
		// does: the starts must still keep to a 1000 ms grid.
		uint32_t now = 0;
		while (now < 10500) {
			chip.now = now; g_slept = 0;
			sensor.main(now);
			if (sensor.newData()) { bme680_reading_t r; sensor.getReading(&r); }
			now += g_slept + 1;
		}
		bool grid = chip.triggers.size() >= 10;
		for (size_t i = 2; i < chip.triggers.size(); ++i)
			if (chip.triggers[i].at - chip.triggers[1].at != 1000u * (i - 1)) grid = false;
		std::printf("        %zu measurements, started at %u, %u, %u ... %u ms\n", chip.triggers.size(),
			(unsigned)chip.triggers[0].at, (unsigned)chip.triggers[1].at, (unsigned)chip.triggers[2].at,
			(unsigned)chip.triggers.back().at);
		check(grid, "every start exactly a period after the one before");
	}

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
