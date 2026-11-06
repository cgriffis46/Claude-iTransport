/*
 * vl53l1x_ref_test.cpp
 *
 * ST's own ULDs against the driver, on the same simulated chip
 * (SimVl53l1x). For 1000 random configurations of each chip (the
 * oscillator and PLL too), ST's code (stm32duino's VL53L1X and VL53L4CD
 * classes, BSD-3, Copyright (c) STMicroelectronics: SensorInit(), the
 * Set...() calls, StartRanging()) sets up one chip and the driver
 * another; every register of the two must then agree when ranging
 * starts. Then for random raw results, the driver's reading must agree
 * with ST's Get...() calls (L1X) and GetResult() (L4CD) on the same chip.
 *
 * Built only with -DVL53L1X_REF_DIR=<clone of github.com/stm32duino/VL53L1X>
 * and -DVL53L4CD_REF_DIR=<clone of github.com/stm32duino/VL53L4CD>;
 * test/ref/ stands in for Arduino.h and Wire.h.
 *
 * Expected differences, left out of the comparison: the driver's soft
 * reset (0x0000 ends 1; ST never writes it); and the rates, which ST
 * keeps in 16 bits (x8 can wrap), the driver in 32.
 */

#include <cstdio>
#include <cstdlib>
#include <random>
#include "vl53l1x.h"
#include "Vl53Loop.h"
#include "vl53l1x_class.h"
#include "vl53l4cd_class.h"

using namespace VL53;

// ---- the stand-ins' hooks (test/ref/Arduino.h, Wire.h) ----
SimVl53l1x* g_refChip = nullptr;
TwoWire Wire;
void refDelay(uint32_t ms) { for (uint32_t i = 0; i < ms; ++i) { ++g_refChip->now; g_refChip->tick(); } }
uint32_t refMillis() { return g_refChip->now; }
// A transfer takes about 0.1 ms on a 400 kHz bus: ST's L1X SensorInit()
// polls data-ready with no delay between reads, so time has to pass here.
static int g_transfers = 0;
static void transferTime() { if (++g_transfers % 10 == 0) refDelay(1); }
bool refI2cWrite(const uint8_t* buf, uint16_t len) { transferTime(); return g_refChip->i2cWrite(buf, len); }
bool refI2cRead(uint8_t* buf, uint16_t len) { transferTime(); return g_refChip->i2cRead(buf, len); }

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

template <typename TSensor>
static void runUntilRanging(TSensor& s, SimVl53l1x& chip, uint32_t maxMs) {
	for (uint32_t i = 0; i < maxMs && !s.ranging(); ++i) {
		++chip.now; chip.tick();
		for (int k = 0; k < 3; ++k) s.main(chip.now);
	}
}

template <typename TSensor>
static bool runUntilResult(TSensor& s, SimVl53l1x& chip, uint32_t maxMs) {
	for (uint32_t i = 0; i < maxMs; ++i) {
		++chip.now; chip.tick();
		for (int k = 0; k < 3; ++k) s.main(chip.now);
		if (s.newData()) return true;
	}
	return false;
}

// Every register when ranging started, but 0x0000 (the driver's reset)
// and GPIO1's level.
static int compareImages(const SimVl53l1x& st, const SimVl53l1x& ours, char* where, size_t n) {
	int diffs = 0;
	for (uint16_t r = 1; r < sizeof st.image; ++r) {
		const uint8_t mask = r == 0x31 ? 0xFE : 0xFF;
		if ((st.image[r] & mask) != (ours.image[r] & mask)) {
			if (diffs == 0) std::snprintf(where, n, "0x%04X: ST 0x%02X, driver 0x%02X", r, st.image[r], ours.image[r]);
			++diffs;
		}
	}
	return diffs;
}

static void randomChip(std::mt19937& rng, SimVl53l1x& a, SimVl53l1x& b) {
	const uint16_t osc = (uint16_t)std::uniform_int_distribution<int>(0x0800, 0x1000)(rng);
	const uint16_t pll = (uint16_t)std::uniform_int_distribution<int>(0x0100, 0xFFFF)(rng);
	const uint8_t centre = (uint8_t)std::uniform_int_distribution<int>(0, 255)(rng);
	const uint16_t nvm = (uint16_t)std::uniform_int_distribution<int>(0, 0xFFFF)(rng);
	for (SimVl53l1x* c : {&a, &b}) {
		c->oscFreq = osc; c->pll = pll; c->opticalCentre = centre; c->nvmOffset = nvm;
		c->budgetMs = 5; c->powerOn();
	}
}

static void randomExtras(std::mt19937& rng, vl53l1x_param_t& p) {
	std::uniform_int_distribution<int> coin(0, 1);
	p.set_offset = coin(rng); p.offset_mm = (int16_t)std::uniform_int_distribution<int>(-500, 500)(rng);
	p.set_xtalk = coin(rng); p.xtalk_cps = (uint16_t)std::uniform_int_distribution<int>(0, 65535)(rng);
	p.signal_threshold_kcps = coin(rng) ? (uint16_t)std::uniform_int_distribution<int>(1, 65535)(rng) : 0;
	p.sigma_threshold_mm = coin(rng) ? (uint16_t)std::uniform_int_distribution<int>(1, 0x3FFF)(rng) : 0;
}

static void l1x(std::mt19937& rng) {
	std::printf("VL53L1X: ST's ULD and the driver, 1000 random configurations\n");
	static const uint16_t budgets[] = {15, 20, 33, 50, 100, 200, 500};
	int configDiffs = 0, resultDiffs = 0, runs = 0; char where[96] = "";
	for (int i = 0; i < 1000; ++i) {
		SimVl53l1x st(SimVl53l1x::L1X), ours(SimVl53l1x::L1X);
		randomChip(rng, st, ours);
		vl53l1x_param_t p = {};
		p.chip = vl53_chip_l1x;
		p.distance_mode = std::uniform_int_distribution<int>(0, 1)(rng) ? vl53_mode_short : vl53_mode_long;
		do { p.timing_budget_ms = budgets[std::uniform_int_distribution<int>(0, 6)(rng)]; }
		while (p.timing_budget_ms == 15 && p.distance_mode != vl53_mode_short);
		p.inter_measurement_ms = p.timing_budget_ms + std::uniform_int_distribution<int>(0, 2000)(rng);
		randomExtras(rng, p);
		const bool roi = std::uniform_int_distribution<int>(0, 1)(rng);
		if (roi) { p.roi_x = (uint8_t)std::uniform_int_distribution<int>(4, 16)(rng); p.roi_y = (uint8_t)std::uniform_int_distribution<int>(4, 16)(rng); }

		// ST
		g_refChip = &st;
		TwoWire wire;
		VL53L1X ref(&wire, -1);
		ref.VL53L1X_SensorInit();
		ref.VL53L1X_SetDistanceMode(p.distance_mode == vl53_mode_short ? 1 : 2);
		ref.VL53L1X_SetTimingBudgetInMs(p.timing_budget_ms);
		ref.VL53L1X_SetInterMeasurementInMs((uint16_t)p.inter_measurement_ms);
		if (roi) ref.VL53L1X_SetROI(p.roi_x, p.roi_y);
		if (p.set_offset) ref.VL53L1X_SetOffset(p.offset_mm);
		if (p.set_xtalk) ref.VL53L1X_SetXtalk(p.xtalk_cps);
		if (p.signal_threshold_kcps) ref.VL53L1X_SetSignalThreshold(p.signal_threshold_kcps);
		if (p.sigma_threshold_mm) ref.VL53L1X_SetSigmaThreshold(p.sigma_threshold_mm);
		ref.VL53L1X_StartRanging();

		// The driver (the L4CD drops its first result, so the first reading can take two periods)
		vl53l1x<LoopI2C> tof(p, ours);
		runUntilRanging(tof, ours, 3000);
		if (compareImages(st, ours, where, sizeof where) != 0) { if (configDiffs++ == 0) std::printf("        first: %s (run %d)\n", where, i); }

		// Results: random raw values, read by both from the driver's chip
		for (int k = 0; k < 3; ++k) {
			ours.rawStatus = (uint8_t)std::uniform_int_distribution<int>(0, 31)(rng);
			ours.spadCount = (uint8_t)std::uniform_int_distribution<int>(0, 255)(rng);
			ours.targetMm = (uint16_t)std::uniform_int_distribution<int>(0, 4000)(rng);
			ours.signalCorrRaw = (uint16_t)std::uniform_int_distribution<int>(0, 0x1FFF)(rng);
			ours.ambientRaw = (uint16_t)std::uniform_int_distribution<int>(0, 0x1FFF)(rng);
			if (!runUntilResult(tof, ours, 10000)) { ++resultDiffs; continue; }
			++runs;
			g_refChip = &ours;
			uint16_t d, sig, amb, spads; uint8_t status;
			ref.VL53L1X_GetDistance(&d); ref.VL53L1X_GetSignalRate(&sig); ref.VL53L1X_GetAmbientRate(&amb);
			ref.VL53L1X_GetSpadNb(&spads); ref.VL53L1X_GetRangeStatus(&status);
			const vl53l1x_result_t& r = tof.result();
			// ST's L1X calls don't look at the SPAD count (the driver gives 255 for none, as the L4CD's GetResult() does)
			const uint8_t expectStatus = spads == 0 ? 255 : status;
			if (r.distance_mm != d || (uint16_t)r.signal_kcps != sig || (uint16_t)r.ambient_kcps != amb || r.spads != spads || r.status != expectStatus) {
				if (resultDiffs++ == 0) std::printf("        first result difference: run %d, status %u/%u distance %u/%u\n", i, r.status, expectStatus, r.distance_mm, d);
			}
		}
	}
	std::printf("        %d result readings compared\n", runs);
	check(configDiffs == 0, "every register the same when ranging starts");
	check(resultDiffs == 0, "the same distance, signal, ambient, SPADs and status");
}

static void l4cd(std::mt19937& rng) {
	std::printf("VL53L4CD: ST's ULD and the driver, 1000 random configurations\n");
	int configDiffs = 0, resultDiffs = 0, runs = 0; char where[96] = "";
	for (int i = 0; i < 1000; ++i) {
		SimVl53l1x st(SimVl53l1x::L4CD), ours(SimVl53l1x::L4CD);
		randomChip(rng, st, ours);
		vl53l1x_param_t p = {};
		p.chip = vl53_chip_l4cd;
		p.timing_budget_ms = (uint16_t)std::uniform_int_distribution<int>(10, 200)(rng);
		p.inter_measurement_ms = std::uniform_int_distribution<int>(0, 1)(rng) ? 0
			: p.timing_budget_ms + std::uniform_int_distribution<int>(1, 2000)(rng);
		randomExtras(rng, p);

		g_refChip = &st;
		TwoWire wire;
		VL53L4CD ref(&wire, -1);
		ref.VL53L4CD_SensorInit();
		ref.VL53L4CD_SetRangeTiming(p.timing_budget_ms, p.inter_measurement_ms);
		if (p.set_offset) ref.VL53L4CD_SetOffset(p.offset_mm);
		if (p.set_xtalk) ref.VL53L4CD_SetXtalk(p.xtalk_cps);
		if (p.signal_threshold_kcps) ref.VL53L4CD_SetSignalThreshold(p.signal_threshold_kcps);
		if (p.sigma_threshold_mm) ref.VL53L4CD_SetSigmaThreshold(p.sigma_threshold_mm);
		ref.VL53L4CD_StartRanging();

		vl53l1x<LoopI2C> tof(p, ours);
		runUntilRanging(tof, ours, 3000);
		if (compareImages(st, ours, where, sizeof where) != 0) { if (configDiffs++ == 0) std::printf("        first: %s (run %d)\n", where, i); }

		for (int k = 0; k < 3; ++k) {
			ours.rawStatus = (uint8_t)std::uniform_int_distribution<int>(0, 31)(rng);
			ours.spadCount = (uint8_t)std::uniform_int_distribution<int>(0, 255)(rng);
			ours.targetMm = (uint16_t)std::uniform_int_distribution<int>(0, 1300)(rng);
			ours.signalRaw = (uint16_t)std::uniform_int_distribution<int>(0, 0x1FFF)(rng);
			ours.ambientRaw = (uint16_t)std::uniform_int_distribution<int>(0, 0x1FFF)(rng);
			ours.sigmaRaw = (uint16_t)std::uniform_int_distribution<int>(0, 0xFFFF)(rng);
			if (!runUntilResult(tof, ours, 10000)) { ++resultDiffs; continue; }
			++runs;
			g_refChip = &ours;
			VL53L4CD_Result_t res;
			ref.VL53L4CD_GetResult(&res);
			const vl53l1x_result_t& r = tof.result();
			// ST's GetResult() stops at the status when there are no SPADs
			const bool same = res.range_status == 255 && r.spads == 0 ? r.status == 255
				: (r.status == res.range_status && r.distance_mm == res.distance_mm && (uint16_t)r.signal_kcps == res.signal_rate_kcps
					&& (uint16_t)r.ambient_kcps == res.ambient_rate_kcps && r.sigma_mm == res.sigma_mm && r.spads == res.number_of_spad);
			if (!same && resultDiffs++ == 0) std::printf("        first result difference: run %d, status %u/%u distance %u/%u\n", i, r.status, res.range_status, r.distance_mm, res.distance_mm);
		}
	}
	std::printf("        %d result readings compared\n", runs);
	check(configDiffs == 0, "every register the same when ranging starts");
	check(resultDiffs == 0, "the same distance, signal, ambient, sigma, SPADs and status");
}

int main() {
	std::mt19937 rng(53);
	l1x(rng);
	l4cd(rng);
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
