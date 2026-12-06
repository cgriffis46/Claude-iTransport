/*
 * Host test for hts221<TTransport>. No hardware, HAL or RTOS needed: a
 * simulated chip (test/SimHts221.h) behind a bare ISensorTransport
 * (MockBus, asynchronous) and behind itransport's real I2CTransport with
 * the HAL calls faked (LoopI2C). Covers the start-up (ID, calibration,
 * CTRL_REG1 0 then PD|BDU|ODR), readings against the chip's true values,
 * clamping, the calibration's top bits and signs, the auto-increment bit,
 * periods start to start, a chip clock slower or faster than ours, a wrong
 * ID (nothing written), an absent chip, a flat calibration, a stuck or
 * refused bus, a power cut (stale, restarted), startMeasurement(), tick
 * rollover, and xhts221's sleeps.
 *
 * g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Ihts221/test/stub -Ihts221/test -Ihts221/inc -Iinc -I../iTransport/itransport/inc hts221/test/hts221_test.cpp ../iTransport/itransport/src/I2CTransport.cpp ../iTransport/itransport/src/BusTransport.cpp ../iTransport/itransport/src/DebugLog.cpp -o hts221_test
 */
#include <cmath>
#include <cstdio>
#include <vector>
#include "I2CTransport.h"
#include "xhts221.h"		// pulls in hts221.h. stub/cmsis_os2.h stands in for the RTOS
#include "SimHts221.h"

using namespace HTS221;

uint32_t g_slept = 0;
std::vector<uint32_t> g_delays;

// ---- transport 1: a bare ISensorTransport, finishing one poll later ----
class MockBus : public ISensorTransport {
public:
	explicit MockBus(SimHts221& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.present;
		if (chip.present) chip.write(r, buf, len);
		busy = true; polls = 1; isRead = false;
		return true;
	}
	bool readRegs(uint8_t r, uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.present;
		busy = true; polls = 1; isRead = true; rr = r; dest = buf; n = len;
		return true;
	}
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		if (isRead && !failed) chip.read(rr, dest, n);
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
	SimHts221& chip;
private:
	mutable bool busy = false; mutable int polls = 0;
	bool failed = false, isRead = false; uint8_t rr = 0, n = 0; uint8_t* dest = nullptr;
};

// ---- transport 2: itransport's real I2CTransport, the HAL calls simulated ----
static int g_i2cBus;
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(SimHts221& c) : I2CTransport(&g_i2cBus, HTS221_I2C_ADDR, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) chip.write(reg, p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);
		return true;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) chip.read(reg, p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);
		return true;
	}
	bool halMasterTransmit(uint8_t*, uint16_t) override { return false; }
	bool halMasterReceive(uint8_t*, uint16_t) override { return false; }
	bool halIsDeviceReady(uint32_t, uint32_t) override { return chip.present; }
private:
	SimHts221& chip;
};

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

struct Seen { int readings = 0; float rh = NAN, c = NAN; std::vector<uint32_t> at; };

template <typename TSensor>
Seen run(TSensor& s, SimHts221& chip, uint32_t start, uint32_t ms) {
	Seen seen;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		chip.tick();
		s.main(chip.now);
		if (s.newData()) {
			++seen.readings; seen.rh = s.getHumidity(); seen.c = s.getTemperature(); seen.at.push_back(chip.now);
		}
	}
	return seen;
}

static hts221_param_t param(hts221_odr_t odr = hts221_odr_1hz, uint32_t period = 1000) {
	hts221_param_t p = {};
	p.odr = odr;
	p.period_ms = period;
	return p;
}

template <typename TTransport>
static void normalRun(const char* name) {
	std::printf("%s\n", name);
	SimHts221 chip; chip.trueRh = 47.3; chip.trueC = 23.6;
	hts221<TTransport> s(param(), chip);
	check(std::isnan(s.getHumidity()) && std::isnan(s.getTemperature()), "NAN until the first reading");
	Seen r = run(s, chip, 0, 10500);
	check(r.readings >= 9 && r.readings <= 10, "a reading a second at 1 Hz");
	check(std::fabs(r.rh - 47.3f) < 0.01f, "humidity on the calibration line");
	check(std::fabs(r.c - 23.6f) < 0.01f, "temperature on the calibration line");
	check(chip.ctrl1Writes.size() == 2 && chip.ctrl1Writes[0] == 0x00 && chip.ctrl1Writes[1] == 0x85,
		"CTRL_REG1: 0x00 (off), then 0x85 (PD, BDU, 1 Hz)");
	check(chip.multiByteWithoutIncrement == 0, "every multi-byte read sets the auto-increment bit");
	bool regular = true;
	for (size_t i = 2; i < r.at.size(); ++i) regular = regular && (r.at[i] - r.at[i - 1] >= 990 && r.at[i] - r.at[i - 1] <= 1010);
	check(regular, "readings a period apart");
	check(s.readings() == (uint32_t)r.readings && s.staleRestarts() == 0, "counters");
}

static void calibration() {
	std::printf("calibration and conversion\n");
	uint8_t c[16] = {0};
	c[0] = 66; c[1] = 151; c[2] = 0x10; c[3] = 0x20; c[5] = 0xF0 | 0x2 | (0x3 << 2);
	c[6] = 0x18; c[7] = 0xF4;	// -3048
	c[10] = 0x28; c[11] = 0x23;	// 9000
	c[12] = 0xFE; c[13] = 0xFF;	// -2
	c[14] = 0x00; c[15] = 0x80;	// -32768
	hts221_calib_t k;
	const bool ok = hts221<MockBus>::decodeCalibration(c, k);
	check(ok && k.h_y0 == 33.0f && k.h_y1 == 75.5f, "rH points: x2 / 2");
	check(k.t_y0 == (2 * 256 + 0x10) / 8.0f && k.t_y1 == (3 * 256 + 0x20) / 8.0f, "degC points: 10 bits / 8, top bits from 0x35, its reserved bits ignored");
	check(k.h_x0 == -3048.0f && k.h_x1 == 9000.0f && k.t_x0 == -2.0f && k.t_x1 == -32768.0f, "counts little-endian, signed");
	c[10] = 0x18; c[11] = 0xF4;
	check(!hts221<MockBus>::decodeCalibration(c, k), "flat humidity line refused");

	SimHts221 chip; chip.trueRh = 104; chip.trueC = -20.5;
	hts221<MockBus> s(param(), chip);
	Seen r = run(s, chip, 0, 3000);
	check(r.readings > 0 && r.rh == 100.0f, "humidity clamped to 100");
	check(std::fabs(r.c - (-20.5f)) < 0.01f, "negative temperature (not clamped)");
	chip.trueRh = -3;
	r = run(s, chip, 3000, 2000);
	check(r.readings > 0 && r.rh == 0.0f, "humidity clamped to 0");

	SimHts221 c2; c2.setCalibration(60, 160, 8 * 15 + 3, 8 * 120 + 5, 5000, -7000, -500, 9000);	// lines that fall, T1 above 1 byte
	c2.trueRh = 61.0; c2.trueC = 101.0;
	hts221<MockBus> s2(param(), c2);
	r = run(s2, c2, 0, 3000);
	check(std::fabs(r.rh - 61.0f) < 0.02f && std::fabs(r.c - 101.0f) < 0.02f, "falling humidity line, T1 past 255/8 degrees");
}

static void faults() {
	std::printf("faults\n");
	{
		SimHts221 chip; chip.regs[0x0F] = 0xBD;
		hts221<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 3000);
		check(r.readings == 0 && chip.ctrl1Writes.empty(), "wrong WHO_AM_I: no readings, nothing written");
		chip.regs[0x0F] = 0xBC;
		r = run(s, chip, 3000, 3000);
		check(r.readings > 0, "the right ID later: found");
	}
	{
		SimHts221 chip; chip.present = false;
		hts221<LoopI2C> s(param(), chip);
		Seen r = run(s, chip, 0, 2000);
		check(r.readings == 0 && std::isnan(s.getHumidity()), "absent: no readings, NAN");
		chip.present = true;
		r = run(s, chip, 2000, 3000);
		check(r.readings > 0, "appears later: found and read");
	}
	{
		SimHts221 chip; chip.setCalibration(66, 151, 116, 354, 500, 500, 100, 4800);
		hts221<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 3000);
		check(r.readings == 0 && chip.ctrl1Writes.empty(), "flat calibration: refused before switching on");
	}
	{
		SimHts221 chip;
		hts221<MockBus> s(param(), chip);
		run(s, chip, 0, 3000);
		chip.stuck = true;
		run(s, chip, 3000, 1500);
		check(std::isnan(s.getHumidity()), "stuck transfer: fails, NAN");
		chip.stuck = false;
		Seen r = run(s, chip, 4500, 3000);
		check(r.readings > 0, "recovers once the bus is back");
	}
	{
		SimHts221 chip; chip.refuse = true;
		hts221<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 1000);
		check(r.readings == 0, "refused transfers: no reading");
		chip.refuse = false;
		r = run(s, chip, 1000, 3000);
		check(r.readings > 0, "recovers once transfers are accepted");
	}
	{
		SimHts221 chip;
		hts221<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 5000);
		const uint32_t last = r.at.back();
		chip.powerCut();
		const uint32_t staleAt = last + s.staleMs();
		r = run(s, chip, 5000, staleAt - 5000);
		check(s.staleRestarts() == 0 && s.staleMs() == 3500, "a power cut: not stale before 3 periods + 500 ms from the last reading");
		r = run(s, chip, staleAt, 150);
		check(s.staleRestarts() == 1 && std::isnan(s.getHumidity()), "then stale within a retry: fails, NAN");
		r = run(s, chip, staleAt + 150, 3000);
		check(r.readings > 0 && chip.ctrl1Writes.size() == 4 && chip.ctrl1Writes[3] == 0x85, "switched on again and read");
	}
}

static void clocks() {
	std::printf("chip clock against ours\n");
	for (double scale : {1.03, 0.97}) {
		SimHts221 chip; chip.clockScale = scale;
		hts221<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 60000);
		const int expect = (int)(60000 / (1000 * scale));
		char what[96];
		std::snprintf(what, sizeof what, "chip %s by 3 %%: %d readings for its %d results, never stale",
			scale > 1 ? "slow" : "fast", r.readings, chip.results);
		check(s.staleRestarts() == 0 && r.readings >= expect - 3 && r.readings <= chip.results, what);
		bool fresh = true;
		for (size_t i = 1; i < r.at.size(); ++i) fresh = fresh && r.at[i] - r.at[i - 1] <= 1200;
		check(fresh, "  no gap over 1.2 s between readings");
	}
	SimHts221 chip;
	hts221<MockBus> s(param(hts221_odr_12hz5, 100), chip);
	Seen r = run(s, chip, 0, 2000);
	check(chip.ctrl1Writes.back() == 0x87 && r.readings >= 19 && r.readings <= 20, "12.5 Hz looked at every 100 ms: one reading per period");
	SimHts221 c2;
	hts221<MockBus> s2(param(hts221_odr_7hz, 1000), c2);
	r = run(s2, c2, 0, 5000);
	check(c2.ctrl1Writes.back() == 0x86 && r.readings >= 4 && r.readings <= 6, "7 Hz looked at every second");
}

static void requestsAndRollover() {
	std::printf("requests and rollover\n");
	SimHts221 chip;
	hts221<MockBus> s(param(hts221_odr_1hz, 10000), chip);
	Seen r = run(s, chip, 0, 2000);
	check(r.readings == 1, "the first reading once the chip has one");
	r = run(s, chip, 2000, 5000);
	check(r.readings == 0, "then not before the period");
	s.startMeasurement();
	r = run(s, chip, 7000, 1200);
	check(r.readings == 1, "startMeasurement(): the chip's next result");

	SimHts221 c2;
	hts221<MockBus> s2(param(), c2);
	r = run(s2, c2, 0xFFFFE000u, 16000);
	check(r.readings >= 14 && r.readings <= 15 && s2.staleRestarts() == 0, "keeps its period across the tick wrap");

	hts221_param_t bad = param(); bad.period_ms = 0;
	SimHts221 c3;
	hts221<MockBus> s3(bad, c3);
	r = run(s3, c3, 0, 2000);
	check(r.readings == 0 && c3.ctrl1Writes.empty(), "period 0: refused");
}

static void rtosSleeps() {
	std::printf("xhts221\n");
	SimHts221 chip;
	xhts221<MockBus> s(param(), chip);
	g_delays.clear();
	run(s, chip, 0, 5000);
	bool bounded = !g_delays.empty();
	for (uint32_t d : g_delays) bounded = bounded && d >= 1 && d <= 100;
	check(bounded, "every sleep between 1 and 100 ms");
}

int main() {
	normalRun<MockBus>("hts221<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("hts221<LoopI2C>: itransport's I2CTransport");
	calibration();
	faults();
	clocks();
	requestsAndRollover();
	rtosSleeps();
	std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
	return g_failures ? 1 : 0;
}
