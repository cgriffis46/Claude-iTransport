/*
 * vl53l0x_test.cpp
 *
 * Host test for vl53l0x<TTransport>. No hardware, HAL or RTOS needed.
 * IT is the itransport folder (iTransport/itransport):
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc -I. -Istub \
 *       -I$IT/inc -I<isensor>/inc vl53l0x_test.cpp \
 *       $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp -o vl53l0x_test
 *
 * The chip is test/SimVl53l0x.h; vl53l0x_ref_test.cpp runs Pololu's
 * library on the same simulated chip and compares what each leaves in it.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xvl53l0x.h"	// pulls in vl53l0x.h. stub/cmsis_os2.h stands in for the RTOS
#include "Vl53l0xLoop.h"

using namespace VL53;

SimOs g_os;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// Runs main() three times a ms, like a bare metal loop on a 400 kHz bus.
template <typename TSensor>
int run(TSensor& s, SimVl53l0x& chip, uint32_t start, uint32_t ms, uint32_t* firstAt = nullptr) {
	int results = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		chip.tick();
		for (int k = 0; k < 3; ++k) s.main(chip.now);
		if (s.newData()) {
			if (firstAt && results == 0) *firstAt = chip.now;
			++results;
		}
	}
	return results;
}

static vl53l0x_param_t params() {
	vl53l0x_param_t p = {};
	p.io_2v8 = true;
	return p;
}

template <typename TTransport>
void normalRun(const char* name) {
	std::printf("%s\n", name);
	SimVl53l0x chip;
	vl53l0x<TTransport> tof(params(), chip);
	uint16_t mm = 0;
	check(!tof.GetDistance(&mm) && std::isnan(tof.getRange()) && tof.result().status == 255, "nothing before the first result");
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 2000, &firstAt);
	std::printf("        %d results in 2 s, the first at %u ms; budget %u us; %d polls of 0x13\n", n, (unsigned)firstAt,
		(unsigned)tof.budgetUs(), chip.readyPolls);
	check(tof.ranging() && chip.resets == 1 && chip.startModes.size() == 1 && chip.startModes[0] == 0x02,
		"one soft reset, then back to back (0x02)");
	check(n >= 55 && n <= 60, "a result every 33 ms");
	check(tof.budgetUs() > 30000 && tof.budgetUs() < 36000 && tof.periodMs() == (tof.budgetUs() + 999) / 1000,
		"init()'s budget, about 33 ms (the period)");
	check(tof.GetDistance(&mm) && mm == 600 && std::fabs(tof.getRange() - 0.6f) < 1e-6f, "600 mm");
	const vl53l0x_result_t& r = tof.result();
	check(r.status == 0 && r.device_status == 11 && r.spads == 12 && r.signal_kcps == 0x300u * 1000 / 128
		&& r.ambient_kcps == 0x20u * 1000 / 128, "status 0 (11), 12 SPADs, signal and ambient 9.7 MCPS in kcps");
	check(chip.image[0][0x89] == 0x01, "pads at 2.8 V (io_2v8: 0x89 bit 0)");
	check(chip.image[0][0x60] == 0x00 && chip.count(0, 0x60) == 2, "0x60 |= 0x12, then the tuning's 0x00");
	check(chip.imageWord(0, 0x44) == 0x0020 && chip.count(0, 0x44) == 2, "0x44: 0.25 MCPS (32), and again by the tuning (0x00, 0x20)");
	check(chip.image[0][0x01] == 0xE8, "sequence steps 0xE8");
	check(chip.singleSeq.size() == 2 && chip.singleSeq[0] == 0x01 && chip.singleSeq[1] == 0x02
		&& chip.singleModes[0] == 0x41 && chip.singleModes[1] == 0x01, "VHV (0x41, steps 0x01), then phase calibration (0x01, steps 0x02)");
	check(chip.image[0][0x0A] == 0x04 && (chip.image[0][0x84] & 0x10) == 0, "GPIO1: a new sample, active low");
	check(tof.spadCount() == 5 && tof.spadAperture(), "5 aperture reference SPADs from NVM");
	// 5 aperture SPADs from 12 on: 0xB0 and the low half of 0xB1 cleared, 12..16 kept
	check(chip.image[0][0xB0] == 0x00 && chip.image[0][0xB1] == 0xF0 && chip.image[0][0xB2] == 0x01
		&& chip.image[0][0xB3] == 0 && chip.image[0][0xB4] == 0 && chip.image[0][0xB5] == 0, "reference SPAD map cut to them");
	check(chip.image[1][0x30] == 0x20 && chip.image[0][0x30] == 0x09 && chip.image[1][0x46] == 0x05 && chip.image[0][0x46] == 0x25,
		"ST's tuning, page 0 and page 1 kept apart");
	check(chip.badStop == 0 && chip.writesWhileRanging == 0 && chip.overruns == 0, "stop variable restored; nothing written while ranging; no overruns");
	check(chip.readyPolls < n * 8, "0x13 polled from three quarters of a period");
}

static void pads18() {
	std::printf("io_2v8 false\n");
	SimVl53l0x chip;
	vl53l0x_param_t p = params(); p.io_2v8 = false;
	vl53l0x<LoopI2C> tof(p, chip);
	run(tof, chip, 0, 500);
	check(tof.ranging() && chip.image[0][0x89] == 0x00 && chip.count(0, 0x89) == 0, "0x89 left alone (1.8 V pads)");
}

static void timing() {
	std::printf("timing arithmetic (Pololu's)\n");
	check(vl53l0x_timing_t::decodeTimeout(0x0096) == 0x97 && vl53l0x_timing_t::decodeTimeout(0x01FE) == (0xFE << 1) + 1
		&& vl53l0x_timing_t::decodeTimeout(0x2001) == 1, "decodeTimeout: LSB << MSB, + 1; shifts past 16 bits leave 1");
	check(vl53l0x_timing_t::encodeTimeout(0x97) == 0x0096 && vl53l0x_timing_t::encodeTimeout(0x1FD) == 0x01FE
		&& vl53l0x_timing_t::encodeTimeout(0) == 0, "encodeTimeout its inverse");
	check(vl53l0x_timing_t::mclksToUs(0x97, 14) == ((0x97u * ((2304u * 14 * 1655 + 500) / 1000)) + 500) / 1000,
		"macro period 2304 x pclks x 1.655 ns");
	vl53l0x_timing_t t = {};
	t.seq = 0xF8; t.msrc = 0x25; t.preVcsel = 0x06; t.preTimeout = 0x0096; t.finalVcsel = 0x04; t.finalTimeout = 0x01FE;
	const uint32_t b = t.getBudget();
	t.seq = 0xE8;
	const uint16_t before = t.finalTimeout;
	check(t.setBudget(b) && t.finalTimeout != before && t.budgetUs == b, "init's budget, reset for steps 0xE8 (longer final range)");
	vl53l0x_timing_t u = t;
	check(!u.setBudget(3000) && u.finalTimeout == t.finalTimeout, "a budget too short for the steps: refused, nothing changed");
	check(u.setPreVcsel(18) && u.preVcsel == 8 && !u.setPreVcsel(13) && u.setFinalVcsel(14) && u.finalVcsel == 6 && !u.setFinalVcsel(16),
		"VCSEL periods: 12..18 and 8..14, even; others refused");
}

static void longRange() {
	std::printf("Pololu's long range set-up (0.1 MCPS, VCSEL 18/14), 200 ms budget, timed every 250 ms\n");
	SimVl53l0x chip; chip.measureMs = 200;
	vl53l0x_param_t p = params();
	p.signal_limit_kcps = 100; p.pre_vcsel_pclks = 18; p.final_vcsel_pclks = 14; p.timing_budget_us = 200000; p.inter_measurement_ms = 250;
	vl53l0x<LoopI2C> tof(p, chip);
	const int n = run(tof, chip, 0, 3000);
	check(chip.imageWord(0, 0x44) == 12, "signal limit 0.1 MCPS (12 in 9.7)");
	check(chip.image[0][0x50] == 8 && chip.image[0][0x57] == 0x50 && chip.image[0][0x70] == 6 && chip.image[0][0x48] == 0x48
		&& chip.image[0][0x32] == 0x03 && chip.image[0][0x30] == 0x07 && chip.image[1][0x30] == 0x20, "VCSEL 18 and 14 and their phase registers");
	check(chip.singleSeq.size() == 4 && chip.singleSeq[2] == 0x02 && chip.singleSeq[3] == 0x02, "a phase calibration after each VCSEL change");
	check(tof.budgetUs() == 200000 && tof.periodMs() == 250, "200 ms budget, 250 ms period");
	const uint32_t im = ((uint32_t)chip.image[0][0x04] << 24) | ((uint32_t)chip.image[0][0x05] << 16) | ((uint32_t)chip.image[0][0x06] << 8) | chip.image[0][0x07];
	check(chip.startModes.size() == 1 && chip.startModes[0] == 0x04 && im == 250u * 0xA5, "timed (0x04), 0x04 = 250 x the oscillator (0xF8)");
	check(n >= 10 && n <= 12, "a result every 250 ms");
}

static void faults() {
	std::printf("faults\n");
	{
		SimVl53l0x chip; chip.modelId = 0xEA; chip.powerOn();	// anything but 0xEE
		vl53l0x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1000) == 0 && chip.resets == 0 && chip.writes.empty(), "not a VL53L0X: nothing written, not even the reset");
	}
	{
		SimVl53l0x chip; chip.neverBoots = true;
		vl53l0x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 700) == 0 && chip.resets == 2, "never boots after the reset: 500 ms, then reset again (it was a VL53L0X)");
		chip.neverBoots = false; chip.powerOn();
		check(run(tof, chip, 700, 1500) >= 20, "boots: recovers");
	}
	{
		SimVl53l0x chip; chip.nvmStuck = true;
		vl53l0x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1000) == 0 && chip.resets == 2, "the NVM handshake never answers (page 7 left): fails, page 0, reset again");
		chip.nvmStuck = false;
		check(run(tof, chip, 1000, 1500) >= 20, "then it works");
	}
	{
		SimVl53l0x chip; chip.neverMeasures = true;
		vl53l0x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1300) == 0 && chip.resets >= 2 && chip.startModes.empty(), "the VHV calibration never ends: fails");
	}
	{
		SimVl53l0x chip; chip.present = false;
		vl53l0x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 500) == 0, "absent: nothing");
		chip.present = true;
		check(run(tof, chip, 500, 1000) >= 20, "plugged in: found");
	}
	{
		SimVl53l0x chip; chip.stuck = true;
		vl53l0x<MockBus> tof(params(), chip);
		run(tof, chip, 0, 500);
		check(!tof.ranging(), "stuck bus: never ranging");
	}
	{
		SimVl53l0x chip;
		vl53l0x<LoopI2C> tof(params(), chip);
		run(tof, chip, 0, 1000);
		chip.neverMeasures = true;
		check(run(tof, chip, 1000, 400) == 0 && !tof.ranging() && chip.resets == 2, "results stop: two periods + 200 ms, then from the reset");
		chip.neverMeasures = false;
		check(run(tof, chip, 1400, 1000) >= 20, "back to ranging");
		chip.powerOn();
		run(tof, chip, 2400, 1000);
		check(tof.ranging() && chip.isRanging(), "a chip that lost its power is found stopped and set up again");
	}
}

static void statuses() {
	std::printf("range status\n");
	check(vl53l0x_map_status(11 << 3) == 0 && vl53l0x_map_status(4 << 3) == 2 && vl53l0x_map_status(8 << 3) == 3
		&& vl53l0x_map_status(10 << 3) == 3 && vl53l0x_map_status(6 << 3) == 4 && vl53l0x_map_status(9 << 3) == 4
		&& vl53l0x_map_status(1 << 3) == 5 && vl53l0x_map_status(3 << 3) == 5 && vl53l0x_map_status(0) == 255
		&& vl53l0x_map_status(5 << 3) == 255 && vl53l0x_map_status(15 << 3) == 255 && vl53l0x_map_status((11 << 3) | 0x87) == 0,
		"ST's map from (0x14 & 0x78) >> 3");
	SimVl53l0x chip;
	vl53l0x<LoopI2C> tof(params(), chip);
	run(tof, chip, 0, 600);
	chip.deviceStatus = 4; chip.rangeMm = 8190;	// nothing there
	run(tof, chip, 600, 100);
	uint16_t mm;
	check(tof.result().status == 2 && !tof.GetDistance(&mm) && mm == 8190 && std::isnan(tof.getRange()), "nothing in range: signal fail, 8190, no range");
	chip.deviceStatus = 11; chip.rangeMm = 250;
	run(tof, chip, 700, 100);
	check(tof.GetDistance(&mm) && mm == 250, "a target again");
}

static void reconfigureRun() {
	std::printf("reconfigure() while ranging\n");
	SimVl53l0x chip;
	vl53l0x<LoopI2C> tof(params(), chip);
	run(tof, chip, 0, 600);
	vl53l0x_param_t p = params(); p.timing_budget_us = 20000; chip.measureMs = 20;
	tof.reconfigure(p);
	const int n = run(tof, chip, 600, 1000);
	check(chip.resets == 2 && tof.budgetUs() == 20000 && tof.periodMs() == 20, "from the reset, 20 ms budget");
	check(n >= 40 && chip.writesWhileRanging == 0, "a result every 20 ms; nothing written while ranging");
}

static void interrupts() {
	std::printf("GPIO1 interrupt\n");
	SimVl53l0x chip;
	vl53l0x_param_t p = params(); p.use_interrupt = true;
	vl53l0x<LoopI2C> tof(p, chip);
	chip.onInterrupt = [&tof]() { tof.onInt(); };
	int n = 0, pollsAtFirst = 0;
	for (uint32_t t = 0; t < 2000; ++t) {
		chip.now = t; chip.tick();
		for (int k = 0; k < 3; ++k) tof.main(t);
		if (tof.newData()) { if (n == 0) pollsAtFirst = chip.readyPolls; ++n; }
	}
	check(n >= 55, "a result every 33 ms");
	check(chip.readyPolls - pollsAtFirst == n - 1, "one read of 0x13 per result");
}

static void rollover() {
	std::printf("tick rollover\n");
	SimVl53l0x chip; chip.now = 0xFFFFFE00u; chip.powerOn();
	vl53l0x<LoopI2C> tof(params(), chip);
	check(run(tof, chip, 0xFFFFFE00u, 2000) >= 55, "results across the 32-bit ms wrap");
}

static void rtos() {
	std::printf("xvl53l0x (CMSIS-RTOS2)\n");
	SimVl53l0x chip;
	vl53l0x_param_t p = params(); p.use_interrupt = true;
	xvl53l0x<LoopI2C> tof(p, chip);
	run(tof, chip, 0, 600);
	uint32_t longest = 0; for (uint32_t w : g_os.waits) if (w > longest) longest = w;
	check(!g_os.waits.empty() && longest <= 100, "sleeps on its thread flag, never more than 100 ms");
	tof.onInt();
	check((g_os.flags & 0x00200000u) != 0, "onInt() sets the thread's flag (0x00200000)");
	g_os.flags = 0;
}

int main() {
	normalRun<MockBus>("vl53l0x<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("vl53l0x<LoopI2C>: itransport's I2CTransport");
	pads18();
	timing();
	longRange();
	faults();
	statuses();
	reconfigureRun();
	interrupts();
	rollover();
	rtos();
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
