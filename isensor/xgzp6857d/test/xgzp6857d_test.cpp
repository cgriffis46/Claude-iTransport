/*
 * Host test for xgzp6857d<TTransport>. No hardware, HAL or RTOS needed:
 * a simulated chip (registers 0x06..0x0A, 0x30 with Sco, 0xA5) behind a
 * bare ISensorTransport (MockBus, asynchronous) and behind itransport's
 * real I2CTransport with the HAL calls faked (LoopI2C). Covers readings
 * (positive and negative pressure, K, temperature), the command written,
 * the conversion polled until Sco clears, periods start to start, an
 * absent chip, a chip that appears later, a conversion that never ends, a
 * stuck transfer, refused transfers, K = 0, startMeasurement(), tick
 * rollover, and xxgzp6857d's sleeps.
 *
 * g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Ixgzp6857d/test/stub -Ixgzp6857d/inc -Iinc -I../iTransport/itransport/inc xgzp6857d/test/xgzp6857d_test.cpp ../iTransport/itransport/src/I2CTransport.cpp ../iTransport/itransport/src/BusTransport.cpp ../iTransport/itransport/src/DebugLog.cpp -o xgzp6857d_test
 */
#include <cmath>
#include <cstdio>
#include <vector>
#include "I2CTransport.h"
#include "xxgzp6857d.h"		// pulls in xgzp6857d.h. stub/cmsis_os2.h stands in for the RTOS

using namespace XGZP6857D;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

// ---- simulated XGZP6857D, register level ----
struct MockChip {
	uint32_t now = 0;
	bool present = true;
	bool stuck = false;						// transfers never complete
	bool refuse = false;					// the transport can't start one
	bool neverDone = false;					// Sco never clears
	uint32_t conversionMs = 9;				// Sco clears this long after the command
	int32_t pressureRaw = 0;				// what the next conversion puts out
	int16_t tempRaw = 0;
	uint8_t regs[256] = {0};
	uint32_t convStart = 0;
	bool converting = false;
	int commands = 0;						// conversion commands seen
	uint8_t lastCommand = 0;
	int polls = 0;

	MockChip() { regs[0xA5] = 0x10; }		// some configuration value; the driver doesn't check it
	void tick() {
		if (converting && !neverDone && now - convStart >= conversionMs) {
			converting = false;
			const uint32_t p = (uint32_t)pressureRaw & 0xFFFFFFu;
			regs[0x06] = (uint8_t)(p >> 16); regs[0x07] = (uint8_t)(p >> 8); regs[0x08] = (uint8_t)p;
			regs[0x09] = (uint8_t)((uint16_t)tempRaw >> 8); regs[0x0A] = (uint8_t)tempRaw;
			regs[0x30] &= (uint8_t)~0x08;
		}
	}
	void write(uint8_t r, uint8_t v) {
		regs[r] = v;
		if (r == 0x30) {
			++commands; lastCommand = v;
			if (v & 0x08) { converting = true; convStart = now; }
		}
	}
	uint8_t read(uint8_t r) { tick(); if (r == 0x30) ++polls; return regs[r]; }
};

// ---- transport 1: a bare ISensorTransport, finishing one poll later ----
class MockBus : public ISensorTransport {
public:
	explicit MockBus(MockChip& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.present;
		if (chip.present) for (uint8_t i = 0; i < len; ++i) chip.write((uint8_t)(r + i), buf[i]);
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
		if (isRead && !failed) for (uint8_t i = 0; i < n; ++i) dest[i] = chip.read((uint8_t)(rr + i));
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
private:
	MockChip& chip;
	mutable bool busy = false; mutable int polls = 0;
	bool failed = false, isRead = false; uint8_t rr = 0, n = 0; uint8_t* dest = nullptr;
};

// ---- transport 2: itransport's real I2CTransport, with the HAL calls simulated ----
static int g_i2cBus;	// stands in for &hi2c1
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(MockChip& c) : I2CTransport(&g_i2cBus, XGZP6857D_I2C_ADDR, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) for (uint16_t i = 0; i < size; ++i) chip.write((uint8_t)(reg + i), p[i]);
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);	// what the I2C interrupt does
		return true;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) for (uint16_t i = 0; i < size; ++i) p[i] = chip.read((uint8_t)(reg + i));
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);
		return true;
	}
	bool halMasterTransmit(uint8_t*, uint16_t) override { return false; }
	bool halMasterReceive(uint8_t*, uint16_t) override { return false; }
	bool halIsDeviceReady(uint32_t, uint32_t) override { return chip.present; }
private:
	MockChip& chip;
};

// ---- harness ----
static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

struct Seen { int readings = 0; float p = NAN, t = NAN; std::vector<uint32_t> at; };

// main() once a ms, like a bare metal loop.
template <typename TSensor>
Seen run(TSensor& s, MockChip& chip, uint32_t start, uint32_t ms) {
	Seen seen;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		chip.tick();
		s.main(chip.now);
		if (s.newData()) {
			++seen.readings; seen.p = s.pressurePa(); seen.t = s.temperatureC(); seen.at.push_back(chip.now);
		}
	}
	return seen;
}

static xgzp6857d_param_t param(uint16_t k = 512, uint32_t period = 100) {
	xgzp6857d_param_t p = {};
	p.k = k;
	p.period_ms = period;
	return p;
}

template <typename TTransport>
static void normalRun(const char* name) {
	std::printf("%s\n", name);
	MockChip chip;
	chip.pressureRaw = 1500 * 512 + 256;	// 1500.5 Pa at K 512 (0-10 kPa)
	chip.tempRaw = (int16_t)(23.5 * 256);
	xgzp6857d<TTransport> s(param(), chip);
	check(std::isnan(s.pressurePa()) && std::isnan(s.temperatureC()), "NAN until the first reading");
	Seen r = run(s, chip, 0, 1000);
	check(r.readings >= 9 && r.readings <= 11, "about one reading per 100 ms period");
	check(std::fabs(r.p - 1500.5f) < 1e-3f, "pressure = raw / K");
	check(std::fabs(r.t - 23.5f) < 1e-4f, "temperature = raw / 256");
	check(chip.lastCommand == 0x0A, "command 0x0A to 0x30: Sco and a combined conversion");
	check(chip.polls >= r.readings, "Sco polled before each read");
	bool regular = true;
	for (size_t i = 2; i < r.at.size(); ++i) regular = regular && (r.at[i] - r.at[i - 1] == 100);
	check(regular, "periods run start to start (100 ms apart, not 100 + conversion)");
}

static void signedAndK() {
	std::printf("signs and ranges\n");
	MockChip chip;
	chip.pressureRaw = -1024;				// a small vacuum on a gauge part: -2 Pa at K 512
	chip.tempRaw = (int16_t)(-5.25 * 256);
	xgzp6857d<MockBus> s(param(), chip);
	Seen r = run(s, chip, 0, 300);
	check(r.readings > 0 && std::fabs(r.p - (-2.0f)) < 1e-4f, "negative pressure sign extended from 24 bits");
	check(std::fabs(r.t - (-5.25f)) < 1e-4f, "negative temperature");
	check(s.rawPressure() == -1024, "raw counts kept");
	const uint8_t full[5] = {0x7F, 0xFF, 0xFF, 0x80, 0x00};
	check(xgzp6857d<MockBus>::pressureCounts(full) == 8388607, "largest positive count");
	const uint8_t neg[5] = {0x80, 0x00, 0x00, 0x7F, 0xFF};
	check(xgzp6857d<MockBus>::pressureCounts(neg) == -8388608 && xgzp6857d<MockBus>::temperatureCounts(full) == -32768,
		"most negative counts");
	MockChip c2;
	c2.pressureRaw = 3000 * 1024;
	xgzp6857d<MockBus> s5(param(1024), c2);	// a 0-5 kPa part
	r = run(s5, c2, 0, 300);
	check(std::fabs(r.p - 3000.0f) < 1e-3f, "K 1024 for a 4-8 kPa part");
	MockChip c3;
	xgzp6857d<MockBus> s0(param(0), c3);	// no range given
	r = run(s0, c3, 0, 1000);
	check(r.readings == 0 && c3.commands == 0, "K = 0: never reads (it couldn't be reported right)");
}

static void faults() {
	std::printf("faults\n");
	{
		MockChip chip; chip.present = false;
		xgzp6857d<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 1000);
		check(r.readings == 0 && std::isnan(s.pressurePa()), "absent: no readings, NAN");
		chip.present = true; chip.pressureRaw = 512 * 100;
		r = run(s, chip, 1000, 1000);
		check(r.readings > 0 && std::fabs(r.p - 100.0f) < 1e-3f, "appears later: found and read");
	}
	{
		MockChip chip; chip.pressureRaw = 512 * 50;
		xgzp6857d<MockBus> s(param(), chip);
		run(s, chip, 0, 500);
		check(std::fabs(s.pressurePa() - 50.0f) < 1e-3f, "reading before the stall");
		chip.neverDone = true;
		Seen r = run(s, chip, 500, 300);
		check(std::isnan(s.pressurePa()), "a conversion that never ends: fails, NAN (no stale value)");
		chip.neverDone = false;
		r = run(s, chip, 800, 500);
		check(r.readings > 0, "recovers once conversions end again");
	}
	{
		MockChip chip; chip.pressureRaw = 512 * 50;
		xgzp6857d<MockBus> s(param(), chip);
		run(s, chip, 0, 300);
		chip.stuck = true;
		run(s, chip, 300, 400);
		check(std::isnan(s.pressurePa()), "stuck transfer: land timeout, NAN");
		chip.stuck = false;
		Seen r = run(s, chip, 700, 600);
		check(r.readings > 0, "recovers once the bus is back");
	}
	{
		MockChip chip; chip.refuse = true;
		xgzp6857d<MockBus> s(param(), chip);
		Seen r = run(s, chip, 0, 500);
		check(r.readings == 0, "refused transfers: issue timeout, no reading");
		chip.refuse = false;
		r = run(s, chip, 500, 600);
		check(r.readings > 0, "recovers once transfers are accepted");
	}
}

static void requestsAndRollover() {
	std::printf("requests and rollover\n");
	MockChip chip; chip.pressureRaw = 512 * 10;
	xgzp6857d<MockBus> s(param(512, 5000), chip);
	Seen r = run(s, chip, 0, 100);
	check(r.readings == 1, "the first reading at once");
	r = run(s, chip, 100, 1000);
	check(r.readings == 0, "then not before the period");
	s.startMeasurement();
	r = run(s, chip, 1100, 50);
	check(r.readings == 1, "startMeasurement(): a reading now");

	// A thread that only gets to run every 7 ms: start to start, the
	// periods average 100 ms; counted from each late start they'd drift.
	MockChip c1; c1.pressureRaw = 512 * 30;
	xgzp6857d<MockBus> s1(param(), c1);
	std::vector<uint32_t> at;
	for (uint32_t t = 0; t < 5000; t += 7) {
		c1.now = t; c1.tick();
		s1.main(t);
		if (s1.newData()) at.push_back(t);
	}
	const double avg = at.size() > 2 ? double(at.back() - at[1]) / double(at.size() - 2) : 0;
	check(avg > 99.0 && avg < 101.0, "late wake-ups don't add up: periods average 100 ms");

	MockChip c2; c2.pressureRaw = 512 * 20;
	xgzp6857d<MockBus> s2(param(), c2);
	r = run(s2, c2, 0xFFFFFE00u, 1024);		// across the 32 bit ms wrap
	check(r.readings >= 9 && r.readings <= 11, "keeps its period across the tick wrap");
}

static void rtosSleeps() {
	std::printf("xxgzp6857d\n");
	MockChip chip; chip.pressureRaw = 512;
	xxgzp6857d<MockBus> s(param(512, 1000), chip);
	g_delays.clear();
	run(s, chip, 0, 2000);
	bool bounded = !g_delays.empty();
	for (uint32_t d : g_delays) bounded = bounded && d >= 1 && d <= 100;
	check(bounded, "every sleep between 1 and 100 ms (startMeasurement() seen promptly)");
	bool convWait = false;
	for (uint32_t d : g_delays) convWait = convWait || d == xgzp6857d_conversion_ms;
	check(convWait, "sleeps out the conversion time");
}

int main() {
	normalRun<MockBus>("xgzp6857d<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("xgzp6857d<LoopI2C>: itransport's I2CTransport");
	signedAndK();
	faults();
	requestsAndRollover();
	rtosSleeps();
	std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
	return g_failures ? 1 : 0;
}
