/*
 * vl53l7cx_ref_test.cpp
 *
 * ST's own ULD against the driver, on the same simulated chip
 * (SimVl53l8cx made a VL53L7CX). For random chips (their NVM offset data)
 * and random parameters, ST's code (the VL53L7CX class from stm32duino's
 * VL53L7CX library 1.0.3, ULD "VL53L7CX_1.2.3", BSD-3: is_alive(), init(),
 * set_resolution(), set_ranging_frequency_hz(), set_ranging_mode(),
 * set_integration_time_ms(), set_sharpener_percent(), set_target_order(),
 * start_ranging()) sets up one chip over its own I2C code (TwoWire, 32 byte
 * pieces: vl53l1x/test/ref's Wire.h and Arduino.h stand in) and the driver
 * another over itransport's I2cBlockTransport: pages 0 and 1, the command
 * area, every DCI value and every offset, crosstalk and configuration block
 * sent must then be the same. Then for random raw frames, the driver's
 * results must be the ones ST's get_ranging_data() reads from the same
 * chip, zone by zone and target by target. Then both stop (ST's
 * stop_ranging()) and are set up again with other parameters, and are
 * compared again.
 *
 * REF_N targets per zone (1 by default), the same for both: built twice
 * by CMake, as vl53l7cx_ref_test (1) and vl53l7cx_ref4_test (4), ST's code
 * compiled each time with -DVL53L7CX_NB_TARGET_PER_ZONE=REF_N
 * -DVL53L7CX_DISABLE_MOTION_INDICATOR. Only with
 * -DVL53L7CX_REF_DIR=<clone of stm32duino/VL53L7CX>. ST's vl53l7cx_api.cpp
 * includes its own buffers (the same file as third_party/st's), private to
 * it as C++ consts: the driver's come from src/vl53l7cx_buffers.c.
 */

#include <cstdio>
#include <random>
#include <vector>
#include "vl53l7cx.h"
#include "Vl53l7cxLoop.h"
#include "vl53l7cx_class.h"

#ifndef REF_N
#define REF_N 1
#endif

using namespace VL53;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- Arduino and Wire for ST's class: the simulated chip on I2C ----
static SimVl53l8cx* g_chip = nullptr;
static int g_transfers = 0;
static void transferTime() { if (++g_transfers % 40 == 0) { ++g_chip->now; g_chip->tick(); } }
TwoWire Wire;
bool refI2cWrite(const uint8_t* buf, uint16_t len) { transferTime(); return g_chip->i2cWrite(buf, len); }
bool refI2cRead(uint8_t* buf, uint16_t len) { transferTime(); return g_chip->i2cRead(buf, len); }
void refDelay(uint32_t ms) { for (uint32_t i = 0; i < ms; ++i) { ++g_chip->now; g_chip->tick(); } }
uint32_t refMillis() { return g_chip ? g_chip->now : 0; }

// ST's class, with its device structure reachable (data_read_size, streamcount).
class RefL7 : public VL53L7CX {
public:
	RefL7() : VL53L7CX(&Wire, -1) {}
	VL53L7CX_Configuration& dev() { return _dev; }
};

template <typename TSensor>
static bool runUntil(TSensor& s, SimVl53l8cx& chip, uint32_t maxMs, bool (*done)(TSensor&)) {
	for (uint32_t i = 0; i < maxMs; ++i) {
		++chip.now; chip.tick();
		for (int k = 0; k < 3; ++k) s.main(chip.now);
		if (done(s)) return true;
	}
	return false;
}

typedef vl53l7cx<LoopI2c, REF_N> Driver;
static bool isRanging(Driver& d) { return d.ranging(); }
static bool hasFrame(Driver& d) { return d.newData(); }

static vl53l7cx_param_t randomParam(std::mt19937& rng) {
	auto pick = [&rng](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	vl53l7cx_param_t p = {};
	p.resolution = pick(0, 1) ? 64 : 16;
	p.frequency_hz = (uint8_t)pick(1, p.resolution == 64 ? 15 : 60);
	p.mode = pick(0, 1) ? vl53l8cx_autonomous : vl53l8cx_continuous;
	p.integration_ms = pick(0, 2) ? (uint16_t)pick(2, 1000) : 0;
	p.sharpener_percent = pick(0, 1) ? (uint8_t)pick(0, 99) : 0xFF;
	p.target_order = (vl53l8cx_order_t)pick(0, 2);
	return p;
}

// What ST's application does with the same parameters
static uint8_t stConfigure(RefL7& st, const vl53l7cx_param_t& p) {
	uint8_t s = 0;
	s |= st.vl53l7cx_set_resolution(p.resolution);
	s |= st.vl53l7cx_set_ranging_frequency_hz(p.frequency_hz);
	s |= st.vl53l7cx_set_ranging_mode((uint8_t)p.mode);
	if (p.mode == vl53l8cx_autonomous && p.integration_ms) s |= st.vl53l7cx_set_integration_time_ms(p.integration_ms);
	if (p.sharpener_percent != 0xFF) s |= st.vl53l7cx_set_sharpener_percent(p.sharpener_percent);
	if (p.target_order != vl53l8cx_order_keep) s |= st.vl53l7cx_set_target_order((uint8_t)p.target_order);
	s |= st.vl53l7cx_start_ranging();
	return s;
}

static int compareChips(const SimVl53l8cx& a, const SimVl53l8cx& b, char* where, size_t n) {
	int diffs = 0;
	auto note = [&](const char* what) { if (diffs++ == 0) std::snprintf(where, n, "%s", what); };
	if (memcmp(a.page[0], b.page[0], 0x8000) != 0) note("page 0");
	if (memcmp(a.page[1], b.page[1], 0x8000) != 0) note("page 1");
	if (memcmp(&a.page[2][0x2C00], &b.page[2][0x2C00], 0x400) != 0) note("page 2 command area");
	if (a.dci != b.dci) {
		for (auto& kv : a.dci) {
			auto it = b.dci.find(kv.first);
			if (it == b.dci.end() || it->second != kv.second) { static char s[64]; std::snprintf(s, sizeof s, "DCI 0x%04X", kv.first); note(s); break; }
		}
		if (diffs == 0) note("DCI (extra index)");
	}
	if (a.dciWrites != b.dciWrites) note("DCI writes' order");
	if (a.regWrites != b.regWrites) {
		size_t i = 0;
		while (i < a.regWrites.size() && i < b.regWrites.size() && a.regWrites[i] == b.regWrites[i]) ++i;
		static char s[96];
		std::snprintf(s, sizeof s, "register write %zu of %zu/%zu: ST %08X, driver %08X", i, a.regWrites.size(), b.regWrites.size(),
			i < a.regWrites.size() ? a.regWrites[i] : 0u, i < b.regWrites.size() ? b.regWrites[i] : 0u);
		note(s);
	}
	if (a.offsets != b.offsets) note("offset data");
	if (a.xtalks != b.xtalks) note("crosstalk data");
	if (a.configs != b.configs) note("default configuration");
	if (a.firmwareBytes != b.firmwareBytes) note("firmware bytes");
	if (a.mcuBoots != b.mcuBoots || a.refused != b.refused) note("MCU boots or refused commands");
	return diffs;
}

static void randomScene(std::mt19937& rng, SimVl53l8cx& c) {
	auto pick = [&rng](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	c.siliconTemp = (int8_t)pick(-40, 90);
	for (int z = 0; z < 64; ++z) {
		c.rawAmbient[z] = (uint32_t)pick(0, 0x7FFFFFFF); c.rawSpads[z] = (uint32_t)pick(0, 0xFFFFF);
		c.nbTarget[z] = (uint8_t)pick(0, REF_N);
	}
	for (int k = 0; k < 256; ++k) {
		c.rawSignal[k] = (uint32_t)pick(0, 0x7FFFFFFF); c.rawReflect[k] = (uint8_t)pick(0, 255);
		c.status[k] = (uint8_t)pick(0, 13); c.rawSigma[k] = (uint16_t)pick(0, 0xFFFF);
		c.rawDistance[k] = (int16_t)pick(-32768, 32767);
	}
}

static VL53L7CX_ResultsData g_res;

static int compareResults(const Driver& d, int* negatives) {
	const auto& r = d.results();
	const uint32_t zones = r.zones;
	int diffs = 0;
	if (r.silicon_temp_c != g_res.silicon_temp_degc) ++diffs;
	for (uint32_t z = 0; z < zones; ++z) {
		if (r.ambient_per_spad[z] != g_res.ambient_per_spad[z] || r.nb_target_detected[z] != g_res.nb_target_detected[z]
			|| r.nb_spads_enabled[z] != g_res.nb_spads_enabled[z]) ++diffs;
	}
	for (uint32_t k = 0; k < zones * REF_N; ++k) {
		if (r.signal_per_spad[k] != g_res.signal_per_spad[k] || r.range_sigma_mm[k] != g_res.range_sigma_mm[k]
			|| r.distance_mm[k] != g_res.distance_mm[k] || r.reflectance[k] != g_res.reflectance[k]
			|| r.target_status[k] != g_res.target_status[k]) ++diffs;
		if (r.distance_mm[k] < 0) ++*negatives;
	}
	return diffs;
}

int main() {
	std::mt19937 rng(0x7C + REF_N);
	auto pick = [&rng](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
	std::printf("ST's ULD VL53L7CX_1.2.3 and the driver, %d target(s) per zone, 200 random chips and set-ups\n", REF_N);
	int setupDiffs = 0, stStatus = 0, notRanging = 0, frameDiffs = 0, frames = 0, reDiffs = 0, stopDiffs = 0, negatives = 0;
	int zeroDistances = 0;
	char where[96] = "";
	static RefL7* st_ = nullptr;
	for (int run = 0; run < 200; ++run) {
		SimVl53l7cx st, ours;
		for (int k = 0; k < 492; ++k) st.nvm[k] = ours.nvm[k] = (uint8_t)pick(0, 255);
		const vl53l7cx_param_t p = randomParam(rng);

		// ST, as its init_sensor() does after the LPn cycle
		g_chip = &st;
		delete st_; st_ = new RefL7();
		RefL7& ref = *st_;
		uint8_t alive = 0;
		uint8_t s = ref.vl53l7cx_is_alive(&alive);
		if (!alive) s |= 0x80;
		s |= ref.vl53l7cx_init();
		s |= stConfigure(ref, p);
		if (s) { if (stStatus++ == 0) std::printf("        ST's status %u (run %d)\n", s, run); continue; }

		// The driver
		Driver tof(p, ours);
		if (!runUntil<Driver>(tof, ours, 8000, isRanging)) { ++notRanging; continue; }
		if (compareChips(st, ours, where, sizeof where)) { if (setupDiffs++ == 0) std::printf("        first set-up difference: %s (run %d, res %u)\n", where, run, p.resolution); }
		if (tof.frameBytes() != ref.dev().data_read_size) ++setupDiffs;

		// Frames: ST's get_ranging_data() on the frame the driver just read
		for (int f = 0; f < 3; ++f) {
			randomScene(rng, ours);
			if (!runUntil<Driver>(tof, ours, 3000, hasFrame)) { ++frameDiffs; continue; }
			g_chip = &ours;
			ref.dev().streamcount = 255;
			memset(&g_res, 0, sizeof g_res);
			const uint8_t gs = ref.vl53l7cx_get_ranging_data(&g_res);
			++frames;
			const int d = compareResults(tof, &negatives) + (gs != 0);
			for (uint32_t k = 0; k < (uint32_t)tof.results().zones * REF_N; ++k) if (tof.results().distance_mm[k] == 0) ++zeroDistances;
			if (d && frameDiffs++ == 0) std::printf("        first frame difference: run %d frame %d (%d values, ST status %u)\n", run, f, d, gs);
		}

		// Stop and set up again: ST's stop_ranging() and set-up, the driver's reconfigure()
		const vl53l7cx_param_t q = randomParam(rng);
		g_chip = &st;
		uint8_t s2 = ref.vl53l7cx_stop_ranging();
		s2 |= stConfigure(ref, q);
		g_chip = &ours;
		tof.reconfigure(q);
		const int startsBefore = ours.starts;
		bool again = false;
		for (uint32_t i = 0; i < 8000 && !again; ++i) {
			++ours.now; ours.tick();
			for (int k = 0; k < 3; ++k) tof.main(ours.now);
			again = ours.starts > startsBefore && tof.ranging();
		}
		if (s2 || !again || st.stops != ours.stops) { if (stopDiffs++ == 0) std::printf("        stop: ST %u, driver %d, stops %d/%d (run %d)\n", s2, again, st.stops, ours.stops, run); continue; }
		if (compareChips(st, ours, where, sizeof where)) { if (reDiffs++ == 0) std::printf("        first difference after a reconfigure: %s (run %d)\n", where, run); }
	}
	delete st_;
	std::printf("        %d frames compared, %d distances clamped to 0 or 0 already\n", frames, zeroDistances);
	check(stStatus == 0 && notRanging == 0, "both set up and ranging every time");
	check(setupDiffs == 0, "pages 0 and 1, the command area, every DCI value, offset, crosstalk and configuration the same");
	check(frameDiffs == 0 && negatives == 0, "every zone's and target's values the same as ST's get_ranging_data() (no negative distance)");
	check(stopDiffs == 0 && reDiffs == 0, "stopped and set up again the same");
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
