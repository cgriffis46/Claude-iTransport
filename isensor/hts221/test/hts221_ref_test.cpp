/*
 * hts221_ref_test: ST's own HTS221 driver (stm32-hts221: hts221.c and
 * hts221_reg.c, BSD-3, compiled as C) and hts221<> on the same simulated
 * chip (SimHts221.h), 3000 random chips: calibration bytes (every field,
 * the temperatures' top bits, signs), output counts over the whole int16
 * range (so humidity is clamped both ways). ST's flow is its BSP's:
 * HTS221_Init() (ODR 1 Hz), HUM_Enable, TEMP_Enable, then
 * GetHumidity/GetTemperature. Checked equal: humidity and temperature as
 * floats, bit for bit, and every register 0x00..0x3F at the end (so
 * CTRL_REG1 and AV_CONF are left the same).
 *
 * Built by CMake with -DHTS221_REF_DIR=<stm32-hts221 clone>; ST's header
 * is included by its full path (HTS221_REF_HEADER), since ours has the
 * same name.
 */
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include "hts221.h"
#include "SimHts221.h"
extern "C" {
#include HTS221_REF_HEADER
}

using namespace HTS221;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- ST's side: its bus functions on a simulated chip ----
static SimHts221* g_st;
static int32_t stWrite(uint16_t, uint16_t reg, uint8_t* p, uint16_t len) { g_st->write((uint8_t)reg, p, len); return 0; }
static int32_t stRead(uint16_t, uint16_t reg, uint8_t* p, uint16_t len) { g_st->read((uint8_t)reg, p, len); return 0; }
static int32_t stInit(void) { return 0; }
static int32_t stGetTick(void) { return (int32_t)g_st->now; }
static void stDelay(uint32_t ms) { g_st->now += ms; g_st->tick(); }

// ---- ours: a bare transport, completing at once ----
class Bus : public ISensorTransport {
public:
	explicit Bus(SimHts221& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { chip.write(r, &v, 1); return true; }
	bool writeRegs(uint8_t r, const uint8_t* b, uint8_t n) override { chip.write(r, b, n); return true; }
	bool readRegs(uint8_t r, uint8_t* b, uint8_t n) override { chip.read(r, b, n); return true; }
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override { return false; }
	bool lastOpFailed() const override { return false; }
	bool checkDevice() override { return true; }
private:
	SimHts221& chip;
};

static bool same(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

int main() {
	std::mt19937 rng(20261206);
	auto u8 = [&] { return (uint8_t)(rng() & 0xFF); };
	auto i16 = [&] { return (int16_t)(uint16_t)(rng() & 0xFFFF); };
	const int N = 3000;
	int valuesSame = 0, regsSame = 0, ran = 0, clampedLow = 0, clampedHigh = 0;
	for (int i = 0; i < N; ++i) {
		const uint8_t h0 = u8(), h1 = u8();
		const uint16_t t0 = (uint16_t)(rng() & 0x3FF), t1 = (uint16_t)(rng() & 0x3FF);
		// Counts: sometimes near each other or at the extremes, mostly anything.
		int16_t hx0 = i16(), hx1 = i16(), tx0 = i16(), tx1 = i16();
		if (i % 7 == 0) { hx1 = (int16_t)(hx0 + 1 + (rng() % 3)); tx1 = (int16_t)(tx0 - 1); }
		if (i % 11 == 0) { hx0 = -32768; hx1 = 32767; }
		if (hx0 == hx1 || tx0 == tx1) continue;		// flat: ST divides by zero, ours refuses (hts221_test)
		const int16_t rh = (i % 5 == 0) ? (int16_t)(hx0 + (int16_t)(rng() % 64) - 32) : i16();
		const int16_t rt = i16();

		SimHts221 a, b;
		for (SimHts221* s : {&a, &b}) {
			s->setCalibration(h0, h1, t0, t1, hx0, hx1, tx0, tx1);
			s->regs[0x34] = (uint8_t)i; s->regs[0x38] = (uint8_t)(i * 3);	// reserved bytes: anything
			s->forceRaw = true; s->forcedH = rh; s->forcedT = rt;
		}

		// ST
		g_st = &a;
		HTS221_Object_t obj; std::memset(&obj, 0, sizeof obj);
		HTS221_IO_t io; std::memset(&io, 0, sizeof io);
		io.Init = stInit; io.DeInit = stInit; io.BusType = HTS221_I2C_BUS; io.Address = HTS221_I2C_ADDRESS;
		io.WriteReg = stWrite; io.ReadReg = stRead; io.GetTick = stGetTick; io.Delay = stDelay;
		float stH = NAN, stT = NAN;
		bool stOk = HTS221_RegisterBusIO(&obj, &io) == HTS221_OK && HTS221_Init(&obj) == HTS221_OK
			&& HTS221_HUM_Enable(&obj) == HTS221_OK && HTS221_TEMP_Enable(&obj) == HTS221_OK;
		a.now += 1100; a.tick();
		stOk = stOk && HTS221_HUM_GetHumidity(&obj, &stH) == HTS221_OK && HTS221_TEMP_GetTemperature(&obj, &stT) == HTS221_OK;

		// ours
		hts221_param_t p = {}; p.odr = hts221_odr_1hz; p.period_ms = 1000;
		hts221<Bus> d(p, b);
		bool got = false;
		for (uint32_t t = 0; t < 3000 && !got; ++t) { b.now = t; b.tick(); d.main(t); got = d.newData(); }
		if (!stOk || !got) { std::printf("    chip %d: ST %d, ours %d\n", i, stOk, got); continue; }
		++ran;
		if (same(stH, d.getHumidity()) && same(stT, d.getTemperature())) ++valuesSame;
		else if (valuesSame + 5 > ran) std::printf("    chip %d: ST %.9g %.9g, ours %.9g %.9g\n", i, stH, stT, d.getHumidity(), d.getTemperature());
		if (stH == 0.0f) ++clampedLow;
		if (stH == 100.0f) ++clampedHigh;
		a.regs[0x27] = b.regs[0x27];	// STATUS: ST doesn't wait on it, so its bits can differ
		if (std::memcmp(a.regs, b.regs, 0x40) == 0) ++regsSame;
		else std::printf("    chip %d: registers differ (CTRL_REG1 ST %02X ours %02X)\n", i, a.regs[0x20], b.regs[0x20]);
	}
	char what[120];
	std::snprintf(what, sizeof what, "%d random chips run by both (%d clamped to 0, %d to 100)", ran, clampedLow, clampedHigh);
	check(ran > N * 9 / 10 && clampedLow > 50 && clampedHigh > 50, what);
	std::snprintf(what, sizeof what, "humidity and temperature the same, bit for bit: %d of %d", valuesSame, ran);
	check(valuesSame == ran, what);
	std::snprintf(what, sizeof what, "registers 0x00..0x3F the same at the end: %d of %d", regsSame, ran);
	check(regsSame == ran, what);
	std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
	return g_failures ? 1 : 0;
}
