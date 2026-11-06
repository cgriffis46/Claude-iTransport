/*
 * vl53l0x_ref_test.cpp
 *
 * Pololu's VL53L0X library against the driver, on the same simulated
 * chip (SimVl53l0x). For 1000 random chips (reference SPAD count and
 * type, the NVM's SPAD map, the oscillator, the stop variable) and
 * random parameters, Pololu's code (init(), setSignalRateLimit(),
 * setVcselPulsePeriod() pre-range then final range,
 * setMeasurementTimingBudget(), startContinuous()) sets up one chip and
 * the driver another; every register on every page of the two must then
 * agree when ranging starts, and the budgets kept must be the same. Then
 * the driver's range must be the one readRangeContinuousMillimeters()
 * reads from the same chip.
 *
 * Built only with -DVL53L0X_REF_DIR=<clone of github.com/pololu/vl53l0x-arduino>;
 * isensor/vl53l1x/test/ref/ stands in for Arduino.h and Wire.h.
 *
 * Expected difference, left out: the driver's soft reset (0xBF), which
 * the simulation doesn't keep as a register.
 */

#include <cstdio>
#include <random>
#include "vl53l0x.h"
#include "Vl53l0xLoop.h"
// The budget Pololu keeps (measurement_timing_budget_us) is private; its
// getMeasurementTimingBudget() recomputes it from the registers, which
// round, and overwrites it.
#define private public
#include "VL53L0X.h"
#undef private

using namespace VL53;

// ---- the stand-ins' hooks ----
static SimVl53l0x* g_refChip = nullptr;
TwoWire Wire;
void refDelay(uint32_t ms) { for (uint32_t i = 0; i < ms; ++i) { ++g_refChip->now; g_refChip->tick(); } }
uint32_t refMillis() { return g_refChip->now; }
// About 0.1 ms a transfer: Pololu polls with no delay between reads.
static int g_transfers = 0;
static void transferTime() { if (++g_transfers % 10 == 0) refDelay(1); }
bool refI2cWrite(const uint8_t* buf, uint16_t len) { transferTime(); return g_refChip->i2cWrite(buf, len); }
bool refI2cRead(uint8_t* buf, uint16_t len) { transferTime(); return g_refChip->i2cRead(buf, len); }

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

int main() {
	std::mt19937 rng(0x53);
	auto pick = [&rng](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	std::printf("Pololu's VL53L0X library and the driver, 1000 random chips and set-ups\n");
	int configDiffs = 0, budgetDiffs = 0, rangeDiffs = 0, refused = 0, ranges = 0;
	for (int i = 0; i < 1000; ++i) {
		SimVl53l0x pol, ours;
		const uint8_t spad = (uint8_t)(pick(1, 44) | (pick(0, 1) << 7));
		uint8_t map[6]; for (auto& b : map) b = (uint8_t)pick(0, 255);
		const uint16_t osc = (uint16_t)pick(1, 0x3FF);
		const uint8_t stop = (uint8_t)pick(0, 255);
		for (SimVl53l0x* c : {&pol, &ours}) {
			c->spadInfo = spad; memcpy(c->refMap, map, 6); c->osc = osc; c->stopVariable = stop; c->measureMs = 5;
			c->powerOn();
		}
		vl53l0x_param_t p = {};
		p.io_2v8 = pick(0, 1);
		p.signal_limit_kcps = pick(0, 1) ? 0 : (uint32_t)pick(1, 511990);
		static const uint8_t pres[] = {0, 12, 14, 16, 18, 13};
		static const uint8_t finals[] = {0, 8, 10, 12, 14, 9};
		p.pre_vcsel_pclks = pres[pick(0, 5)];
		p.final_vcsel_pclks = finals[pick(0, 5)];
		p.timing_budget_us = pick(0, 1) ? 0 : (uint32_t)pick(5000, 500000);
		p.inter_measurement_ms = pick(0, 1) ? 0 : (uint32_t)pick(1, 1000);

		// Pololu
		g_refChip = &pol;
		VL53L0X ref;
		ref.init(p.io_2v8);
		if (p.signal_limit_kcps) ref.setSignalRateLimit((float)p.signal_limit_kcps / 1000.0f);
		if (p.pre_vcsel_pclks) ref.setVcselPulsePeriod(VL53L0X::VcselPeriodPreRange, p.pre_vcsel_pclks);
		if (p.final_vcsel_pclks) ref.setVcselPulsePeriod(VL53L0X::VcselPeriodFinalRange, p.final_vcsel_pclks);
		if (p.timing_budget_us && !ref.setMeasurementTimingBudget(p.timing_budget_us)) ++refused;
		ref.startContinuous(p.inter_measurement_ms);

		// The driver
		vl53l0x<LoopI2C> tof(p, ours);
		for (uint32_t t = 0; t < 3000 && !tof.ranging(); ++t) { ++ours.now; ours.tick(); for (int k = 0; k < 3; ++k) tof.main(ours.now); }

		int diffs = 0; char where[80] = "";
		for (int pg = 0; pg < 8; ++pg) for (int r = 0; r < 256; ++r) {
			if (pol.image[pg][r] != ours.image[pg][r]) {
				if (diffs++ == 0) std::snprintf(where, sizeof where, "page %d 0x%02X: Pololu 0x%02X, driver 0x%02X", pg, r, pol.image[pg][r], ours.image[pg][r]);
			}
		}
		if (diffs || !tof.ranging()) { if (configDiffs++ == 0) std::printf("        first: %s (run %d, ranging %d)\n", where, i, tof.ranging()); }
		g_refChip = &pol;
		if (ref.measurement_timing_budget_us != tof.budgetUs()) {
			if (budgetDiffs++ == 0) std::printf("        first budget difference: run %d, Pololu %u, driver %u\n", i, (unsigned)ref.measurement_timing_budget_us, (unsigned)tof.budgetUs());
		}

		// A range, read by both from the driver's chip
		ours.rangeMm = (uint16_t)pick(0, 8191);
		bool got = false;
		for (uint32_t t = 0; t < 5000 && !got; ++t) { ++ours.now; ours.tick(); for (int k = 0; k < 3; ++k) tof.main(ours.now); got = tof.newData(); }
		if (!got) { ++rangeDiffs; continue; }
		++ranges;
		ours.bank[0][0x13] |= 0x04;	// for Pololu's read: the driver has cleared it
		g_refChip = &ours;
		const uint16_t mm = ref.readRangeContinuousMillimeters();
		if (mm != tof.result().distance_mm && rangeDiffs++ == 0) std::printf("        first range difference: run %d, Pololu %u, driver %u\n", i, mm, tof.result().distance_mm);
	}
	std::printf("        %d budgets Pololu refused (too short for the steps); %d ranges compared\n", refused, ranges);
	check(configDiffs == 0, "every register on every page the same when ranging starts");
	check(budgetDiffs == 0, "the same timing budget kept");
	check(rangeDiffs == 0, "the same range");
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
