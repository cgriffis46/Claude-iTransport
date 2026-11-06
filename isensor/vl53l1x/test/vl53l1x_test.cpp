/*
 * vl53l1x_test.cpp
 *
 * Host test for vl53l1x<TTransport> (VL53L1X and VL53L4CD). No hardware,
 * HAL or RTOS needed. IT is the itransport folder (iTransport/itransport):
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc -I. -Istub \
 *       -I$IT/inc -I<isensor>/inc vl53l1x_test.cpp \
 *       $IT/src/BusTransport.cpp $IT/src/I2CTransport.cpp -o vl53l1x_test
 *
 * The chip is test/SimVl53l1x.h; vl53l1x_ref_test.cpp runs ST's own ULDs
 * on the same simulated chip and compares what they leave in it.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xvl53l1x.h"	// pulls in vl53l1x.h. stub/cmsis_os2.h stands in for the RTOS
#include "Vl53Loop.h"

using namespace VL53;

SimOs g_os;

// ---- harness ----
static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// Runs main() three times a ms, like a bare metal loop on a 400 kHz bus
// (each call issues or lands at most one transfer). Returns results seen.
template <typename TSensor>
int run(TSensor& s, SimVl53l1x& chip, uint32_t start, uint32_t ms, uint32_t* firstAt = nullptr, uint32_t* lastAt = nullptr) {
	int results = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		chip.tick();	// the chip's own time, bus or no bus
		for (int k = 0; k < 3; ++k) s.main(chip.now);
		if (s.newData()) {
			if (firstAt && results == 0) *firstAt = chip.now;
			if (lastAt) *lastAt = chip.now;
			++results;
		}
	}
	return results;
}

static vl53l1x_param_t params(vl53l1x_chip_t c = vl53_chip_any) {
	vl53l1x_param_t p = {};
	p.chip = c;
	p.io_2v8 = true;
	p.distance_mode = vl53_mode_long;
	p.timing_budget_ms = 50;
	p.inter_measurement_ms = 100;
	return p;
}

// The image against ST's default configuration, except the registers the
// parameters set after it (skipFrom..skipTo), the pads (io_2v8) and GPIO1's level.
static bool configIs(const SimVl53l1x& chip, const uint8_t* expect, uint16_t skipFrom = 0, uint16_t skipTo = 0) {
	for (uint16_t r = 0x2D; r <= 0x86; ++r) {
		if ((r >= skipFrom && r <= skipTo) || r == 0x2E || r == 0x2F) continue;
		const uint8_t mask = r == 0x31 ? 0xFE : 0xFF;
		if ((chip.image[r] & mask) != (expect[r - 0x2D] & mask)) { std::printf("        0x%02X is 0x%02X, not 0x%02X\n", r, chip.image[r], expect[r - 0x2D]); return false; }
	}
	return true;
}

template <typename TTransport>
void l1xRun(const char* name) {
	std::printf("%s\n", name);
	SimVl53l1x chip(SimVl53l1x::L1X); chip.budgetMs = 50;
	vl53l1x<TTransport> tof(params(), chip);
	uint16_t mm = 0;
	check(!tof.GetDistance(&mm) && std::isnan(tof.getRange()) && tof.result().status == 255, "nothing before the first result");
	uint32_t firstAt = 0, lastAt = 0;
	const int n = run(tof, chip, 0, 2000, &firstAt, &lastAt);
	std::printf("        %d results in 2 s, the first at %u ms; %d data-ready polls\n", n, (unsigned)firstAt, chip.readyPolls);
	check(tof.chip() == vl53_chip_l1x && tof.ranging(), "a VL53L1X (0xEACC), ranging");
	check(chip.softResets == 1, "one soft reset");
	check(n >= 18 && n <= 20 && firstAt < 200, "a result every 100 ms (inter-measurement period), the first within 200 ms");
	check(tof.GetDistance(&mm) && mm == 504 && std::fabs(tof.getRange() - 0.504f) < 1e-6f,
		"504 mm: the 500 mm target plus the chip's own 4 mm offset, kept");
	const vl53l1x_result_t& r = tof.result();
	check(r.status == 0 && r.spads == 12 && r.signal_kcps == 0x01F0u * 8 && r.ambient_kcps == 0x10u * 8 && r.sigma_mm == 5,
		"status 0, 12 SPADs, signal from 0x0098 x8, ambient x8, sigma /4");
	check(configIs(chip, VL53::vl53l1x_default_config, 0x4B, 0x80) && chip.image[0x2E] == 0x01 && chip.image[0x2F] == 0x01
		&& chip.image[0x30] == 0x01, "ST's L1X default configuration, pads at AVDD (io_2v8), GPIO1 active high");
	uint16_t a, b; vl53l1x_budget_regs(vl53_mode_long, 50, &a, &b);
	check(chip.imageWord(0x5E) == 0x00AD && chip.imageWord(0x61) == 0x00C6 && chip.image[0x4B] == 0x0A
		&& chip.image[0x60] == 0x0F && chip.image[0x63] == 0x0D && chip.image[0x69] == 0xB8
		&& chip.imageWord(0x78) == 0x0F0D && chip.imageWord(0x7A) == 0x0E0E, "long mode, 50 ms budget (0x00AD, 0x00C6)");
	const uint32_t im = ((uint32_t)chip.image[0x6C] << 24) | ((uint32_t)chip.image[0x6D] << 16) | ((uint32_t)chip.image[0x6E] << 8) | chip.image[0x6F];
	check(im == (uint32_t)(0x1AD * 100 * 1.075), "inter-measurement 0x1AD x 100 x 1.075");
	check(chip.image[0x08] == 0x09 && chip.image[0x0B] == 0x00, "VHV: two bounds, from the previous temperature");
	check(chip.count(0x1E) == 0 && chip.count(0x16) == 0 && chip.count(0x7F) == 0 && chip.count(0x64) == 0 && chip.count(0x24) == 0,
		"offset, crosstalk, ROI and thresholds left alone; no L4CD write");
	check(chip.startModes.size() == 2 && chip.startModes[0] == 0x40 && chip.startModes[1] == 0x40, "two starts: SensorInit()'s and ranging's");
	check(chip.writesWhileRanging == 0 && chip.overruns == 0, "nothing written while ranging; every result read before the next");
	check(tof.late() == 0, "none late");
	check(chip.readyPolls < n * 15, "data-ready polled from three quarters of a period");
}

static void l4cdContinuous() {
	std::printf("VL53L4CD, back to back (inter-measurement 0)\n");
	SimVl53l1x chip(SimVl53l1x::L4CD); chip.budgetMs = 20;
	vl53l1x_param_t p = params(vl53_chip_l4cd); p.io_2v8 = false; p.timing_budget_ms = 20; p.inter_measurement_ms = 0;
	vl53l1x<LoopI2C> tof(p, chip);
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 1000, &firstAt);
	std::printf("        %d results in 1 s, the first at %u ms\n", n, (unsigned)firstAt);
	check(tof.chip() == vl53_chip_l4cd && tof.periodMs() == 20, "a VL53L4CD (0xEBAA); period = budget");
	check(chip.startModes.size() == 2 && chip.startModes[1] == 0x21, "started with 0x21 (continuous)");
	check(n >= 46 && n <= 49, "a result every 20 ms");
	// resultAt[0] is SensorInit()'s; [1] the first after the start, dropped
	check(chip.resultAt.size() > 3 && firstAt >= chip.resultAt[2], "the first after a start dropped, as ST's StartRanging()");
	check(configIs(chip, VL53::vl53l4cd_default_config, 0x5E, 0x6F) && chip.image[0x30] == 0x11, "ST's L4CD default configuration, GPIO1 active low");
	uint32_t im; uint16_t a, b; vl53l4cd_timing_regs(0x0BEB, 0x01AD, 20, 0, &im, &a, &b);
	const uint32_t imReg = ((uint32_t)chip.image[0x6C] << 24) | ((uint32_t)chip.image[0x6D] << 16) | ((uint32_t)chip.image[0x6E] << 8) | chip.image[0x6F];
	check(imReg == 0 && chip.imageWord(0x5E) == a && chip.imageWord(0x61) == b, "SetRangeTiming(20, 0)'s registers");
	check(chip.imageWord(0x24) == 0x0500, "0x0024 = 0x0500");
	uint16_t mm = 0;
	check(tof.GetDistance(&mm) && mm == 504 && tof.result().signal_kcps == 0x200u * 8, "504 mm; signal from 0x008E on the L4CD");
	check(chip.writesWhileRanging == 0 && chip.overruns == 0, "nothing written while ranging, no overruns");
}

static void l4cdTiming() {
	std::printf("L4CD timing arithmetic (ST's SetRangeTiming())\n");
	uint32_t im; uint16_t a, b;
	// Worked by hand from ST's code with osc 0x0BEB (3051): macro period
	// (2304 * (2^30 / 3051)) >> 6 = 12668959.
	vl53l4cd_timing_regs(3051, 0x1AD, 50, 0, &im, &a, &b);
	const uint32_t macro = (uint32_t)(2304u * (0x40000000u / 3051u)) >> 6;
	uint32_t ls = (((47500u << 12) + (((macro * 16) >> 6) >> 1)) / ((macro * 16) >> 6)) - 1; uint16_t ms = 0;
	while (ls & 0xFFFFFF00u) { ls >>= 1; ++ms; }
	check(im == 0 && a == (uint16_t)((ms << 8) | (ls & 0xFF)), "50 ms back to back: timeout A from the macro period");
	vl53l4cd_timing_regs(3051, 0xFC00 | 0x1AD, 50, 100, &im, &a, &b);
	check(im == (uint32_t)(1.055f * 100.0f * (float)0x1AD), "autonomous: the PLL's low 10 bits x 100 x 1.055 (float)");
	uint16_t a2, b2; vl53l4cd_timing_regs(3051, 0x1AD, 200, 0, &im, &a2, &b2);
	check(a2 > a && b2 > b, "a longer budget, longer timeouts");
}

static void l4cdAutonomous() {
	std::printf("VL53L4CD, autonomous (inter-measurement 200 ms, budget 50)\n");
	SimVl53l1x chip(SimVl53l1x::L4CD); chip.budgetMs = 50;
	vl53l1x_param_t p = params(vl53_chip_any); p.inter_measurement_ms = 200;
	vl53l1x<LoopI2C> tof(p, chip);
	const int n = run(tof, chip, 0, 2100);
	check(chip.startModes.size() == 2 && chip.startModes[1] == 0x40 && tof.periodMs() == 200, "started with 0x40, 200 ms period");
	check(n >= 8 && n <= 10, "a result every 200 ms");
}

static void wrongChips() {
	std::printf("the wrong chip\n");
	{
		SimVl53l1x chip(SimVl53l1x::L1X);
		vl53l1x<LoopI2C> tof(params(vl53_chip_l4cd), chip);
		check(run(tof, chip, 0, 1000) == 0 && !tof.ranging() && chip.count(0x2D) == 0, "an L1X where an L4CD is expected: refused, nothing configured");
	}
	{
		SimVl53l1x chip(SimVl53l1x::L1X); chip.modelId = 0xEEAA;	// a VL53L0X reads something else again
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1000) == 0 && chip.count(0x2D) == 0, "an unknown model ID: refused, retried");
	}
}

static void startupFaults() {
	std::printf("start-up faults\n");
	{
		SimVl53l1x chip; chip.bootMs = 30;
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 500) >= 3 && chip.nacks > 5 && chip.softResets == 1, "NACKs while it boots (30 ms) are waited out");
	}
	{
		SimVl53l1x chip; chip.neverBoots = true; chip.nackWhileBooting = false;
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1500) == 0 && chip.softResets == 2, "never boots (0x00E5 stays 0): fails after 1 s, and starts again");
		chip.neverBoots = false;
		check(run(tof, chip, 1500, 1500) >= 5, "boots: recovers");
		SimVl53l1x mute; mute.neverBoots = true;	// NACKs everything, the reset included
		vl53l1x<LoopI2C> t2(params(), mute);
		check(run(t2, mute, 0, 1000) == 0 && mute.writes.empty() && mute.nacks >= 8, "never answers: the reset write fails, retried every 100 ms");
	}
	{
		SimVl53l1x chip; chip.neverReady = true;
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1050) == 0 && chip.softResets == 1 && chip.startModes.size() == 1, "SensorInit()'s ranging never ready: waits 1 s");
		check(run(tof, chip, 1050, 300) == 0 && chip.softResets == 2 && chip.startModes.size() == 2, "then fails and starts again");
	}
	{
		SimVl53l1x chip; chip.present = false;
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1000) == 0, "absent: nothing");
		chip.present = true;
		check(run(tof, chip, 1000, 1000) >= 7, "plugged in: found within the backoff");
	}
	{
		SimVl53l1x chip; chip.stuck = true;
		vl53l1x<MockBus> tof(params(), chip);
		run(tof, chip, 0, 1000);
		check(tof.state() == vl53_error_state || tof.state() <= vl53_wait_reset_lo_state, "stuck bus: times out, never ranging");
	}
	{
		SimVl53l1x chip; chip.refuse = true;
		vl53l1x<LoopI2C> tof(params(), chip);
		check(run(tof, chip, 0, 1000) == 0 && chip.writes.empty(), "a transport that won't start: issue timeouts, nothing sent");
		chip.refuse = false;
		check(run(tof, chip, 1000, 1000) >= 7, "then it works");
	}
}

static void rangingFaults() {
	std::printf("ranging faults\n");
	SimVl53l1x chip;
	vl53l1x<LoopI2C> tof(params(), chip);
	run(tof, chip, 0, 1000);
	chip.neverReady = true;
	const int n = run(tof, chip, 1000, 500);
	check(n == 0 && !tof.ranging() && chip.softResets == 2, "results stop: fails after two periods + 200 ms, soft reset again");
	chip.neverReady = false;
	check(run(tof, chip, 1500, 1000) >= 7, "back to ranging");
	chip.powerOn();	// a brown-out behind the driver's back: the chip stops ranging
	run(tof, chip, 2500, 1000);
	check(tof.ranging() && tof.result().status == 0, "a chip that lost its power is found stopped and set up again");
}

static void statuses() {
	std::printf("range status\n");
	check(vl53_map_status(9, false) == 0 && vl53_map_status(6, false) == 1 && vl53_map_status(4, false) == 2 && vl53_map_status(8, false) == 3
		&& vl53_map_status(5, false) == 4 && vl53_map_status(3, false) == 5 && vl53_map_status(19, false) == 6 && vl53_map_status(7, false) == 7
		&& vl53_map_status(12, false) == 9 && vl53_map_status(18, false) == 10 && vl53_map_status(22, false) == 11 && vl53_map_status(23, false) == 12
		&& vl53_map_status(13, false) == 13 && vl53_map_status(0, false) == 255 && vl53_map_status(0xE9, false) == 0
		&& vl53_map_status(28, false) == 255 && vl53_map_status(28, true) == 28 && vl53_map_status(9, true) == 0,
		"ST's map from the raw code (low 5 bits); 24..31 255 on the L1X, unchanged on the L4CD");
	SimVl53l1x chip;
	vl53l1x<LoopI2C> tof(params(), chip);
	run(tof, chip, 0, 500);
	chip.rawStatus = 4;	// signal fail: no target
	run(tof, chip, 500, 300);
	uint16_t mm;
	check(tof.result().status == 2 && !tof.GetDistance(&mm) && std::isnan(tof.getRange()), "signal below threshold: no range");
	chip.rawStatus = 9; chip.spadCount = 0;
	run(tof, chip, 800, 300);
	check(tof.result().status == 255, "no SPADs: no result (255)");
	chip.spadCount = 12;
	run(tof, chip, 1100, 300);
	check(tof.result().status == 0 && tof.GetDistance(&mm), "valid again");
}

static void options() {
	std::printf("parameters\n");
	{
		SimVl53l1x chip; chip.nvmOffset = 0;
		vl53l1x_param_t p = params(); p.set_offset = true; p.offset_mm = -12; p.set_xtalk = true; p.xtalk_cps = 1500;
		p.signal_threshold_kcps = 2048; p.sigma_threshold_mm = 30; p.roi_x = 8; p.roi_y = 8;
		vl53l1x<LoopI2C> tof(p, chip);
		run(tof, chip, 0, 600);
		uint16_t mm = 0; tof.GetDistance(&mm);
		check(chip.imageWord(0x1E) == (uint16_t)(-12 * 4) && chip.imageWord(0x20) == 0 && chip.imageWord(0x22) == 0 && mm == 488,
			"offset -12 mm: 0x001E = -48, inner and outer 0; 488 mm reported");
		check(chip.imageWord(0x16) == (1500 << 9) / 1000 && chip.imageWord(0x18) == 0 && chip.imageWord(0x1A) == 0, "crosstalk 1500 cps in 7.9 kcps");
		check(chip.imageWord(0x66) == 256 && chip.imageWord(0x64) == 120, "signal 2048 kcps (/8), sigma 30 mm (14.2)");
		check(chip.image[0x7F] == 0xC7 && chip.image[0x80] == 0x77, "ROI 8x8 at the chip's optical centre");
	}
	{
		SimVl53l1x chip; chip.opticalCentre = 0xA5;
		vl53l1x_param_t p = params(); p.roi_x = 12; p.roi_y = 2;
		vl53l1x<LoopI2C> tof(p, chip);
		run(tof, chip, 0, 600);
		check(chip.image[0x7F] == 199 && chip.image[0x80] == 0x3B, "ROI 12x2: held to 12x4, centre 199 (over 10)");
	}
	{
		SimVl53l1x chip; chip.budgetMs = 33;
		vl53l1x_param_t p = params(); p.distance_mode = vl53_mode_short; p.timing_budget_ms = 15; p.inter_measurement_ms = 0;
		vl53l1x<LoopI2C> tof(p, chip);
		const int n = run(tof, chip, 0, 1000);
		check(tof.budgetMs() == 15 && tof.periodMs() == 15 && chip.imageWord(0x5E) == 0x001D && chip.image[0x4B] == 0x14 && chip.imageWord(0x78) == 0x0705,
			"short mode 15 ms (short only); inter-measurement raised to the budget");
		check(n > 20, "results come");
	}
	{
		vl53l1x_param_t p = params(vl53_chip_l1x);
		SimVl53l1x c1; p.timing_budget_ms = 40; vl53l1x<MockBus> t1(p, c1); run(t1, c1, 0, 400);
		SimVl53l1x c2; p.timing_budget_ms = 15; vl53l1x<MockBus> t2(p, c2); run(t2, c2, 0, 400);
		SimVl53l1x c3; p.timing_budget_ms = 900; vl53l1x<MockBus> t3(p, c3); run(t3, c3, 0, 400);
		check(t1.budgetMs() == 50 && t2.budgetMs() == 20 && t3.budgetMs() == 500, "L1X budgets: 40 -> 50, 15 in long mode -> 20, 900 -> 500");
		vl53l1x_param_t q = params(vl53_chip_l4cd);
		SimVl53l1x c4(SimVl53l1x::L4CD); q.timing_budget_ms = 5; q.inter_measurement_ms = 3; vl53l1x<MockBus> t4(q, c4); run(t4, c4, 0, 400);
		SimVl53l1x c5(SimVl53l1x::L4CD); q.timing_budget_ms = 300; q.inter_measurement_ms = 0; vl53l1x<MockBus> t5(q, c5); run(t5, c5, 0, 400);
		check(t4.budgetMs() == 10 && t4.periodMs() == 11 && t5.budgetMs() == 200, "L4CD budgets held to 10..200; inter-measurement 3 -> 11");
	}
}

static void reconfigureRun() {
	std::printf("reconfigure() while ranging\n");
	SimVl53l1x chip; chip.budgetMs = 50;
	vl53l1x<LoopI2C> tof(params(), chip);
	run(tof, chip, 0, 1000);
	vl53l1x_param_t p = params(); p.distance_mode = vl53_mode_short; p.timing_budget_ms = 20; p.inter_measurement_ms = 25; p.chip = vl53_chip_l4cd;
	chip.budgetMs = 20;
	tof.reconfigure(p);
	const int before = chip.softResets; const size_t starts = chip.startModes.size();
	const int n = run(tof, chip, 1000, 1000);
	check(chip.startModes.size() == starts + 1 && chip.softResets == before, "stopped and started again, no reset");
	check(chip.image[0x4B] == 0x14 && chip.imageWord(0x5E) == 0x0051 && tof.periodMs() == 25, "short mode, 20 ms, 25 ms period");
	check(n >= 36 && tof.chip() == vl53_chip_l1x, "results every 25 ms; chip unchanged (an L1X still)");
	check(chip.writesWhileRanging == 0, "nothing written while ranging");
}

static void interrupts() {
	std::printf("GPIO1 interrupt\n");
	SimVl53l1x chip; chip.budgetMs = 50;
	vl53l1x_param_t p = params(); p.use_interrupt = true;
	vl53l1x<LoopI2C> tof(p, chip);
	chip.onInterrupt = [&tof]() { tof.onInt(); };
	uint32_t prevAt = 0; int n = 0, slowest = 0, pollsAtFirst = 0;
	for (uint32_t t = 0; t < 2000; ++t) {
		chip.now = t;
		chip.tick();
		for (int k = 0; k < 3; ++k) tof.main(t);
		if (tof.newData()) {
			if (n > 0 && (int)(t - prevAt) > slowest) slowest = (int)(t - prevAt);
			if (n == 0) pollsAtFirst = chip.readyPolls;
			prevAt = t; ++n;
		}
	}
	const int polls = chip.readyPolls;
	check(n >= 18 && slowest <= 102, "a result every 100 ms");
	check(polls - pollsAtFirst == n - 1, "one data-ready read per result once ranging");
	std::printf("        %d results, %d data-ready reads after the first\n", n, polls - pollsAtFirst);
}

static void rollover() {
	std::printf("tick rollover\n");
	SimVl53l1x chip; chip.now = 0xFFFFFE00u; chip.powerOn();
	vl53l1x<LoopI2C> tof(params(), chip);
	check(run(tof, chip, 0xFFFFFE00u, 2000) >= 17, "results across the 32-bit ms wrap");
}

static void rtos() {
	std::printf("xvl53l1x (CMSIS-RTOS2)\n");
	SimVl53l1x chip; chip.budgetMs = 50;
	vl53l1x_param_t p = params(); p.use_interrupt = true;
	xvl53l1x<LoopI2C> tof(p, chip);
	run(tof, chip, 0, 600);
	check(!g_os.waits.empty(), "sleeps on its thread flag");
	uint32_t longest = 0; for (uint32_t w : g_os.waits) if (w > longest) longest = w;
	check(longest <= 100, "never longer than 100 ms (a reconfigure() is seen)");
	g_os.waits.clear(); g_os.tickFreq = 32768;
	run(tof, chip, 600, 100);
	bool scaled = true; for (uint32_t w : g_os.waits) if (w < 32) scaled = false;
	check(!g_os.waits.empty() && scaled, "ms turned into kernel ticks (32768 Hz)");
	g_os.tickFreq = 1000;
	const int sets = g_os.sets;
	tof.onInt();
	check(g_os.sets == sets + 1 && (g_os.flags & 0x00400000u), "onInt() sets the thread's flag (0x00400000)");
	g_os.flags = 0;
}

int main() {
	l1xRun<MockBus>("VL53L1X on vl53l1x<MockBus>: bare ISensorTransport, asynchronous");
	l1xRun<LoopI2C>("VL53L1X on vl53l1x<LoopI2C>: itransport's I2CTransport");
	l4cdContinuous();
	l4cdTiming();
	l4cdAutonomous();
	wrongChips();
	startupFaults();
	rangingFaults();
	statuses();
	options();
	reconfigureRun();
	interrupts();
	rollover();
	rtos();
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
