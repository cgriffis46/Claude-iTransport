/*
 * iaqcore_test.cpp
 *
 * Host test for iaqcore<TTransport>. No hardware, HAL or RTOS needed.
 *
 * The simulated module below was written from the same reading of the
 * datasheet (ams iAQ-Core, v1-00, 2015-Apr-30) as the driver. It shows
 * the driver does what was intended; it cannot show that the intention
 * matches the real module.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "I2CTransport.h"
#include "xiaqcore.h"	// pulls in iaqcore.h. stub/cmsis_os2.h stands in for the RTOS

using namespace IAQCORE;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

// ---- simulated iAQ-Core: answers a read with its 9 bytes, and must never be written to ----
struct MockChip {
	uint32_t now = 0;						// the test's clock
	bool present = true;
	bool stuck = false;						// operations never complete
	bool refuse = false;					// transport cannot start an operation
	uint32_t poweredAt = 0;
	uint32_t warmupMs = 0;					// RUNIN for this long after poweredAt. 0: already warm
	uint16_t co2 = 450;
	uint16_t tvoc = 125;
	uint32_t resistance = 256431;			// the datasheet's typical values
	uint8_t forceStatus = 0xFF;				// 0xFF: by the clock. Anything else: this status
	int busyReads = 0;						// the next this many reads say BUSY, with values half updated
	int reads = 0, shortReads = 0;
	int writeAddressed = 0;					// times the module was addressed with the write bit: must stay 0
	std::vector<uint32_t> readTimes;

	bool read(uint8_t* out, uint16_t n) {
		if (!present) return false;
		++reads; readTimes.push_back(now);
		if (n != 9) ++shortReads;
		uint8_t f[9];
		uint8_t status = 0x00;
		if (forceStatus != 0xFF) status = forceStatus;
		else if ((uint32_t)(now - poweredAt) < warmupMs) status = 0x10;
		uint16_t c = co2; uint16_t t = tvoc; uint32_t r = resistance;
		if (busyReads > 0) { --busyReads; status = 0x01; c = 0xABCD; t = 0x1234; r = 0x00FFFFFF; }	// torn values
		f[0] = (uint8_t)(c >> 8); f[1] = (uint8_t)c; f[2] = status;
		f[3] = (uint8_t)(r >> 24); f[4] = (uint8_t)(r >> 16); f[5] = (uint8_t)(r >> 8); f[6] = (uint8_t)r;
		f[7] = (uint8_t)(t >> 8); f[8] = (uint8_t)t;
		for (uint16_t i = 0; i < n && i < 9; ++i) out[i] = f[i];
		return true;
	}
	bool write() { ++writeAddressed; return present; }	// any address with the write bit
};

// ---- transport 1: a bare ISensorTransport whose operations take time ----
class MockBus : public ISensorTransport {
public:
	explicit MockBus(MockChip& c) : chip(c) {}
	bool writeReg(uint8_t, uint8_t) override { chip.write(); return false; }
	bool writeRegs(uint8_t, const uint8_t*, uint8_t) override { chip.write(); return false; }
	bool readRegs(uint8_t, uint8_t*, uint8_t) override { chip.write(); return false; }	// sends the register number first
	bool writeBytes(const uint8_t*, uint8_t) override { chip.write(); return false; }
	bool readBytes(uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = false;
		busy = true; polls = 1; dest = buf; n = len;
		return true;
	}
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		if (dest && !chip.read(dest, n)) failed = true;				// lands only now
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { chip.write(); return chip.present; }
private:
	MockChip& chip;
	mutable bool busy = false; mutable int polls = 0; mutable bool failed = false;
	uint8_t* dest = nullptr; uint8_t n = 0;
};

// ---- transport 2: itransport's real I2CTransport, with the HAL calls simulated ----
static int g_i2cBus;	// stands in for &hi2c1
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(MockChip& c) : I2CTransport(&g_i2cBus, IAQCORE_I2C_ADDR, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t, uint8_t*, uint16_t) override { chip.write(); return false; }
	bool halMemRead(uint8_t, uint8_t*, uint16_t) override { chip.write(); return false; }
	bool halMasterTransmit(uint8_t*, uint16_t) override { chip.write(); return false; }
	bool halMasterReceive(uint8_t* p, uint16_t size) override {
		const bool ok = chip.read(p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);	// what the I2C interrupt, or error interrupt, does
		return true;
	}
	bool halIsDeviceReady(uint32_t, uint32_t) override { chip.write(); return chip.present; }
private:
	MockChip& chip;
};

// ---- harness ----
static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

struct Seen {
	int readings = 0;
	float co2 = NAN, tvoc = NAN, res = NAN;
	std::vector<iaqcore_status_t> statuses;		// each change, in order
};

// Runs main() once per ms, like a bare metal loop.
template <typename TSensor>
Seen run(TSensor& s, MockChip& chip, uint32_t start, uint32_t ms) {
	Seen seen;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		s.main(chip.now);
		if (s.statusChanged()) seen.statuses.push_back(s.getStatus());
		if (s.newData()) {
			s.getCO2(&seen.co2); s.getTVOC(&seen.tvoc); s.getResistance(&seen.res);
			++seen.readings;
		}
	}
	return seen;
}

static const iaqcore_param_t kContinuous = {iaqcore_continuous, 0};
static const iaqcore_param_t kPulsed = {iaqcore_pulsed, 0};

template <typename TTransport>
void normalRun(const char* name) {
	std::printf("%s\n", name);
	MockChip chip; chip.co2 = 847; chip.tvoc = 231; chip.resistance = 198765;
	iaqcore<TTransport> sensor(kContinuous, chip);
	float v = 0; sensor.getCO2(&v);
	check(std::isnan(v), "NAN before the first reading");
	check(sensor.getStatus() == iaqcore_status_none, "status none before the first read");
	const Seen s = run(sensor, chip, 0, 3500);
	std::printf("        CO2 eq %.0f ppm, TVOC eq %.0f ppb, %.0f Ohm   (%d readings in 3.5 s)\n", s.co2, s.tvoc, s.res, s.readings);
	check(s.co2 == 847.0f && s.tvoc == 231.0f && s.res == 198765.0f, "CO2 847 ppm, TVOC 231 ppb, 198765 Ohm");
	check(s.readings == 4, "a reading at once, then one a second");
	check(chip.reads == 4 && chip.shortReads == 0, "one read of 9 bytes per reading");
	check(s.statuses.size() == 1 && s.statuses[0] == iaqcore_status_ok, "status: OK, reported once");
	check(chip.writeAddressed == 0, "never addressed with the write bit (no checkDevice, no write, no register read)");
}

int main() {
	normalRun<MockBus>("iaqcore<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("iaqcore<LoopI2C>: itransport's I2CTransport");

	std::printf("decode(): the datasheet's own numbers\n");
	{
		// Figures 12 to 15 are not legible bit for bit; these are the
		// typical values of figure 10: 450 ppm, status 0, 256431 Ohm, 125 ppb.
		const uint8_t f[9] = {0x01, 0xC2, 0x00, 0x00, 0x03, 0xE9, 0xAF, 0x00, 0x7D};
		uint16_t co2 = 0, tvoc = 0; int32_t r = 0; iaqcore_status_t st = iaqcore_status_none;
		check(iaqcore<MockBus>::decode(f, &co2, &st, &r, &tvoc) && co2 == 450 && st == iaqcore_status_ok && r == 256431 && tvoc == 125,
			"01 C2 | 00 | 00 03 E9 AF | 00 7D = 450 ppm, OK, 256431 Ohm, 125 ppb");
		// EQ1: byte0 * 2^8 + byte1. EQ2: byte4 * 2^16 + byte5 * 2^8 + byte6. EQ3: byte7 * 2^8 + byte8.
		const uint8_t g[9] = {0x12, 0x34, 0x10, 0x00, 0xAB, 0xCD, 0xEF, 0x56, 0x78};
		check(iaqcore<MockBus>::decode(g, &co2, &st, &r, &tvoc) && co2 == 0x1234 && st == iaqcore_status_runin && r == 0xABCDEF && tvoc == 0x5678,
			"most significant byte first in all three values");
		bool ok = true;
		for (int v = 0; v < 256; ++v) {
			uint8_t h[9] = {0}; h[2] = (uint8_t)v;
			const bool known = (v == 0x00 || v == 0x01 || v == 0x10 || v == 0x80);
			if (iaqcore<MockBus>::decode(h, &co2, &st, &r, &tvoc) != known) ok = false;
		}
		check(ok, "only status 0x00, 0x01, 0x10 and 0x80 are taken");
	}

	std::printf("values past the stated range\n");
	{
		MockChip chip; chip.co2 = 65535; chip.tvoc = 65535; chip.resistance = 0x00FFFFFF;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		const Seen s = run(sensor, chip, 0, 100);
		check(s.readings == 1 && s.co2 == 65535.0f && s.tvoc == 65535.0f && s.res == 16777215.0f, "the largest values the bytes can hold come through unchanged");
	}

	std::printf("warm up (RUNIN)\n");
	{
		MockChip chip; chip.warmupMs = 300000;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		Seen s = run(sensor, chip, 0, 299500);
		float v = 0; sensor.getCO2(&v);
		check(s.readings == 0 && std::isnan(v), "no reading, and NAN, for the 5 minutes");
		check(s.statuses.size() == 1 && s.statuses[0] == iaqcore_status_runin && sensor.warmingUp(), "status: RUNIN, reported once");
		check(sensor.state() != iaqcore_error_state && chip.reads == 300, "not a fault: still read once a second");
		s = run(sensor, chip, 299500, 2000);
		check(s.readings == 2 && s.co2 == 450.0f && !sensor.warmingUp(), "readings start when the module says OK");
		check(s.statuses.size() == 1 && s.statuses[0] == iaqcore_status_ok, "status: OK");
		check(chip.writeAddressed == 0, "never addressed with the write bit");
	}

	std::printf("BUSY: read again\n");
	{
		MockChip chip; chip.co2 = 600;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		run(sensor, chip, 0, 500);
		chip.busyReads = 2; chip.co2 = 700;
		const int before = chip.reads;
		const Seen s = run(sensor, chip, 500, 1000);
		check(s.readings == 1 && s.co2 == 700.0f, "the torn values are never given out; the read after BUSY is");
		check(chip.reads == before + 3, "two BUSY reads and the good one");
		const size_t n = chip.readTimes.size();
		check(chip.readTimes[n - 1] - chip.readTimes[n - 2] >= iaqcore_busy_retry_ms && chip.readTimes[n - 2] - chip.readTimes[n - 3] >= iaqcore_busy_retry_ms, "a gap before each retry");
		check(s.statuses.empty(), "BUSY is not reported as a status change");
		const Seen later = run(sensor, chip, 1500, 3000);
		check(later.readings == 3, "and the one a second rhythm is kept");
	}
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		run(sensor, chip, 0, 500);
		chip.forceStatus = 0x01;
		const int before = chip.reads;
		Seen s = run(sensor, chip, 500, 900);
		float v = 0; sensor.getCO2(&v);
		check(s.readings == 0 && sensor.state() == iaqcore_error_state && std::isnan(v), "BUSY without end: a failure, readings NAN");
		check(chip.reads == before + 1 + iaqcore_busy_retries, "after the first read and 5 retries");
		check(s.statuses.size() == 1 && s.statuses[0] == iaqcore_status_none, "status: none");
		chip.forceStatus = 0xFF;
		s = run(sensor, chip, 1400, 2000);
		check(s.readings >= 1, "recovers when the module stops saying BUSY");
	}

	std::printf("ERROR status\n");
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		run(sensor, chip, 0, 500);
		chip.forceStatus = 0x80;
		Seen s = run(sensor, chip, 500, 5000);
		float c = 0, t = 0, r = 0; sensor.getCO2(&c); sensor.getTVOC(&t); sensor.getResistance(&r);
		check(s.readings == 0 && std::isnan(c) && std::isnan(t) && std::isnan(r), "no reading, all three NAN");
		check(s.statuses.size() == 1 && s.statuses[0] == iaqcore_status_error, "status: ERROR, reported once");
		check(sensor.errorStreak() == 5, "errorStreak() counts them: 5 in 5 s");
		check(sensor.state() != iaqcore_error_state, "the driver itself keeps reading on its period");
		chip.forceStatus = 0xFF;
		s = run(sensor, chip, 5500, 1000);
		check(s.readings == 1 && sensor.errorStreak() == 0, "an OK read gives a reading and clears the streak");
	}

	std::printf("a status that is none of the four\n");
	{
		MockChip chip; chip.forceStatus = 0x42;		// some other chip at 0x5A, or a bus fault
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		const Seen s = run(sensor, chip, 0, 3000);
		check(s.readings == 0 && sensor.state() == iaqcore_error_state, "never a reading: a failure each time");
		check(chip.reads <= 3, "retried no faster than the back-off (1 s)");
		check(chip.writeAddressed == 0, "and still never addressed with the write bit");
	}

	std::printf("iAQ-Core P (pulsed)\n");
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kPulsed, chip);
		check(sensor.periodMs() == 11000, "period 11 s");
		const Seen s = run(sensor, chip, 0, 34000);
		check(s.readings == 4 && chip.reads == 4, "read at 0, 11, 22 and 33 s");
	}
	{
		MockChip chip;
		const iaqcore_param_t p = {iaqcore_continuous, 5000};
		iaqcore<LoopI2C> sensor(p, chip);
		const Seen s = run(sensor, chip, 0, 12000);
		check(sensor.periodMs() == 5000 && s.readings == 3, "period_ms overrides the variant's interval");
	}

	std::printf("startMeasurement(): a reading on request\n");
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kPulsed, chip);
		run(sensor, chip, 0, 3000);
		const int before = chip.reads;
		sensor.startMeasurement();
		check(run(sensor, chip, 3000, 100).readings == 1 && chip.reads == before + 1, "taken at once: a reading within 100 ms");
		check(run(sensor, chip, 3100, 10800).readings == 0 && run(sensor, chip, 13900, 200).readings == 1, "the next one a period after that one");
	}

	std::printf("module absent, then plugged in\n");
	{
		MockChip chip; chip.present = false;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		Seen s = run(sensor, chip, 0, 3000);
		check(s.readings == 0 && sensor.state() == iaqcore_error_state, "no readings while absent");
		check(chip.writeAddressed == 0, "found absent by the read alone, not by a write-bit probe");
		chip.present = true;
		s = run(sensor, chip, 3000, 3000);
		check(s.readings >= 1, "recovers by itself once the module answers");
	}
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		run(sensor, chip, 0, 1500);
		chip.present = false;
		Seen s = run(sensor, chip, 1500, 1500);
		float v = 0; sensor.getCO2(&v);
		check(std::isnan(v) && !s.statuses.empty() && s.statuses.back() == iaqcore_status_none, "unplugged: readings NAN, status none");
	}

	std::printf("operation that never completes\n");
	{
		MockChip chip;
		iaqcore<MockBus> sensor(kContinuous, chip);
		run(sensor, chip, 0, 1010);
		chip.stuck = true;
		run(sensor, chip, 1010, 2000);
		check(sensor.state() == iaqcore_error_state, "gives up after the bus timeout");
		chip.stuck = false;
		check(run(sensor, chip, 3010, 3000).readings >= 1, "recovers when the bus comes back");
	}

	std::printf("transport that cannot start an operation\n");
	{
		MockChip chip;
		iaqcore<MockBus> sensor(kContinuous, chip);
		run(sensor, chip, 0, 500);
		const int before = chip.reads;
		chip.refuse = true;
		check(run(sensor, chip, 500, 2500).readings == 0 && chip.reads == before, "nothing reaches the bus");
		chip.refuse = false;
		check(run(sensor, chip, 3000, 3000).readings >= 1, "recovers when the bus is free");
	}

	std::printf("tick counter rollover\n");
	{
		MockChip chip;
		iaqcore<LoopI2C> sensor(kContinuous, chip);
		const uint32_t start = 0xFFFFFFFFu - 2500;	// wraps 2.5 s into the run
		check(run(sensor, chip, start, 6000).readings == 6, "readings keep their rhythm across the wrap");
	}

	std::printf("xiaqcore: sleep times under an OS\n");
	{
		MockChip chip;
		xiaqcore<MockBus> sensor(kContinuous, chip);
		// Like a thread: main(), then advance the clock by however long
		// main() slept, plus the one tick the loop gives up every cycle.
		uint32_t now = 0; int calls = 0, readings = 0; uint32_t longest = 0;
		g_delays.clear();
		while (now < 60000) {
			chip.now = now; g_slept = 0;
			sensor.main(now); ++calls;
			if (sensor.newData()) { float v; sensor.getCO2(&v); ++readings; }
			now += g_slept + 1;
		}
		for (uint32_t d : g_delays) if (d > longest) longest = d;
		const uint32_t span = chip.readTimes.back() - chip.readTimes.front();
		std::printf("        %d readings in 60 s from %d calls to main(), longest sleep %u ms, first read to last %u ms\n", readings, calls, (unsigned)longest, (unsigned)span);
		check(readings == 60, "one a second");
		check(span >= 59000 && span <= 59005, "start to start: the loop's extra tick each pass doesn't add up over a minute");
		check(longest == 100, "never sleeps longer than 100 ms, so a startMeasurement() request is seen promptly");
		check(calls < 1800, "wakes only when there is something to do");
		check(chip.writeAddressed == 0, "never addressed with the write bit");
	}

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
