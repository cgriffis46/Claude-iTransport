/*
 * ds1307_test.cpp
 *
 * Host test for ds1307<TTransport>. No hardware, HAL or RTOS needed:
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -Istub \
 *       -I../../../iTransport/itransport/inc -I../../inc \
 *       ds1307_test.cpp ../../../iTransport/itransport/src/BusTransport.cpp \
 *       ../../../iTransport/itransport/src/I2CTransport.cpp \
 *       ../../../iTransport/itransport/src/DebugLog.cpp -o ds1307_test
 */

#include <cstdio>
#include <vector>
#include <utility>
#include "I2CTransport.h"
#include "xds1307.h"	// pulls in ds1307.h. stub/cmsis_os2.h stands in for the RTOS

using namespace DS1307;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

static uint8_t toBcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static uint8_t fromBcd(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }

// Days since 1970 by counting, independent of the driver's arithmetic.
static uint32_t slowDays(int y, int m, int d) {
	static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	uint32_t days = 0;
	for (int yy = 1970; yy < y; ++yy) days += ((yy % 4 == 0 && yy % 100 != 0) || yy % 400 == 0) ? 366 : 365;
	for (int mm = 1; mm < m; ++mm) days += md[mm - 1] + ((mm == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) ? 1 : 0);
	return days + (uint32_t)(d - 1);
}

// ---- simulated DS1307 ----
// Keeps its time as seconds since 1970 counted from when it was set, and
// shows it in the registers on every read, as the chip's START latch does.
struct MockChip {
	uint8_t reg[64] = {0};
	uint32_t now = 0;						// the test's clock, ms
	bool present = true;
	bool stuck = false;						// transfers never complete
	bool refuse = false;					// transport cannot start a transfer
	bool twelveHour = false;				// show hours in 12 hour mode
	bool garbage = false;					// time registers read as junk
	uint32_t base = 946684800;				// 2000-01-01 00:00:00, the power-on time
	uint32_t setAtMs = 0;
	bool halted = true;						// CH set at power-on
	int timeWrites = 0;
	std::vector<std::pair<uint8_t,uint8_t>> writes;

	uint32_t current() const { return halted ? base : base + (now - setAtMs) / 1000; }

	void write(uint8_t r, uint8_t v) { writes.push_back({r, v}); reg[r & 0x3F] = v; }
	// After a write transaction: the time registers written take effect.
	void endWrite(uint8_t first, uint8_t len) {
		if (first > 6) return;
		if (first == 0 && len >= 7) {
			++timeWrites;
			const int y = 2000 + fromBcd(reg[6]), mo = fromBcd(reg[5] & 0x1F), d = fromBcd(reg[4] & 0x3F);
			const int h = fromBcd(reg[2] & 0x3F), mi = fromBcd(reg[1] & 0x7F), s = fromBcd(reg[0] & 0x7F);
			base = slowDays(y, mo, d) * 86400u + h * 3600u + mi * 60u + s;
			setAtMs = now;
			halted = (reg[0] & 0x80) != 0;
		}
	}
	uint8_t read(uint8_t r) const {
		if (r > 6) return reg[r & 0x3F];
		if (garbage) { static const uint8_t junk[7] = {0x7A, 0x5F, 0x3F, 0x00, 0x00, 0x00, 0xFA}; return junk[r]; }
		uint32_t t = current();
		uint32_t days = t / 86400u, secs = t % 86400u;
		int y = 1970; for (;;) { uint32_t n = ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 366 : 365; if (days < n) break; days -= n; ++y; }
		static const uint32_t md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
		const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
		int mo = 1; for (;;) { uint32_t n = md[mo - 1] + ((mo == 2 && leap) ? 1 : 0); if (days < n) break; days -= n; ++mo; }
		const int d = (int)days + 1;
		const int h = secs / 3600, mi = secs / 60 % 60, s = secs % 60;
		switch (r) {
		case 0: return (uint8_t)(toBcd(s) | (halted ? 0x80 : 0));
		case 1: return toBcd(mi);
		case 2:
			if (twelveHour) { int h12 = h % 12 == 0 ? 12 : h % 12; return (uint8_t)(0x40 | (h >= 12 ? 0x20 : 0) | toBcd(h12)); }
			return toBcd(h);
		case 3: return reg[3];
		case 4: return toBcd(d);
		case 5: return toBcd(mo);
		default: return toBcd(y - 2000);
		}
	}
	int countReg(uint8_t r) const { int n = 0; for (auto& w : writes) if (w.first == r) ++n; return n; }
};

// ---- transport 1: a bare ISensorTransport whose transfers take time ----
class MockBus : public ISensorTransport {
public:
	explicit MockBus(MockChip& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.present;
		if (chip.present) { for (uint8_t i = 0; i < len; ++i) chip.write(r + i, buf[i]); chip.endWrite(r, len); }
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
		if (isRead && !failed) for (uint8_t i = 0; i < n; ++i) dest[i] = chip.read(rr + i);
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
	explicit LoopI2C(MockChip& c) : I2CTransport(&g_i2cBus, DS1307_ADDR, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) { for (uint16_t i = 0; i < size; ++i) chip.write(reg + i, p[i]); chip.endWrite(reg, (uint8_t)size); }
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);	// what the I2C interrupt does
		return true;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) for (uint16_t i = 0; i < size; ++i) p[i] = chip.read(reg + i);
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

// Runs main() once per ms, like a bare metal loop. Returns readings seen;
// the last one in *last.
template <typename TRtc>
int run(TRtc& rtc, MockChip& chip, uint32_t start, uint32_t ms, ds1307_time_t* last = nullptr) {
	int readings = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		rtc.main(chip.now);
		if (rtc.newData()) {
			ds1307_time_t t;
			if (rtc.getTime(&t)) { ++readings; if (last) *last = t; }
		}
	}
	return readings;
}

static ds1307_time_t makeTime(uint16_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s) {
	ds1307_time_t t = {};
	t.year = y; t.month = mo; t.day = d; t.hour = h; t.minute = mi; t.second = s;
	return t;
}

static bool same(const ds1307_time_t& a, const ds1307_time_t& b) {
	return a.year == b.year && a.month == b.month && a.day == b.day
		&& a.hour == b.hour && a.minute == b.minute && a.second == b.second;
}

template <typename TTransport>
void normalRun(const char* name) {
	std::printf("%s\n", name);
	MockChip chip;
	ds1307_param_t param;
	param.sqw = ds1307_sqw_t::Hz1;
	ds1307<TTransport> rtc(param, chip);
	ds1307_time_t t = {};
	check(!rtc.getTime(&t) && !rtc.running(), "no time before the first read");

	int n = run(rtc, chip, 0, 2500, &t);
	check(n == 3, "a read at once, then one a second");
	check(chip.reg[7] == 0x10, "control register: 1 Hz square wave (0x10)");
	check(t.year == 2000 && t.month == 1 && t.day == 1 && t.hour == 0 && t.second == 0,
		"a new chip reads 2000-01-01 00:00:00");
	check(!rtc.running(), "and reports its oscillator stopped (CH set)");
	check(chip.timeWrites == 0, "a stopped chip is not started on its own");

	check(rtc.setTime(makeTime(2026, 10, 11, 13, 45, 30)), "setTime() takes 2026-10-11 13:45:30");
	check(rtc.setStatus() == ds1307_set_status_t::Pending, "pending until written");
	n = run(rtc, chip, 2500, 150, &t);
	check(chip.timeWrites == 1 && rtc.setStatus() == ds1307_set_status_t::Done, "written within 150 ms, in one transfer");
	check(n == 1 && same(t, makeTime(2026, 10, 11, 13, 45, 30)), "read back at once");
	check(rtc.running(), "oscillator running (CH cleared by the write)");
	check(t.weekday == 0 && chip.reg[3] == 1, "a Sunday: weekday 0, day register 1");
	check(chip.reg[2] == 0x13, "hours written in 24 hour mode (0x13)");

	n = run(rtc, chip, 2650, 3000, &t);
	check(n == 3 && same(t, makeTime(2026, 10, 11, 13, 45, 33)), "keeps time: 13:45:33 at the read 3 s after the write");
	check(chip.countReg(7) == 1, "control register written once");

	// Battery-backed RAM
	uint8_t ram[56];
	check(!rtc.getRam(ram) && rtc.ramReadStatus() == ds1307_set_status_t::None, "no RAM before a readRam()");
	const uint8_t data[8] = {0xA5, 1, 2, 3, 4, 5, 6, 0x5A};
	check(rtc.writeRam(4, data, 8) && rtc.ramWriteStatus() == ds1307_set_status_t::Pending, "writeRam(4, 8 bytes) queued");
	rtc.readRam();
	run(rtc, chip, 5650, 150);
	check(rtc.ramWriteStatus() == ds1307_set_status_t::Done && chip.reg[0x0C] == 0xA5 && chip.reg[0x13] == 0x5A
		&& chip.reg[0x0B] == 0 && chip.reg[0x14] == 0, "written at 0x0C..0x13, nothing either side");
	check(rtc.ramReadStatus() == ds1307_set_status_t::Done && rtc.getRam(ram), "read back after the write");
	bool same8 = true;
	for (int i = 0; i < 8; ++i) if (ram[4 + i] != data[i]) same8 = false;
	check(same8 && ram[0] == 0 && ram[55] == 0, "getRam() holds all 56 bytes, the write among them");
	uint8_t big[33] = {0};
	check(!rtc.writeRam(0, big, 33) && !rtc.writeRam(50, big, 7) && !rtc.writeRam(56, big, 1) && !rtc.writeRam(0, big, 0)
		&& rtc.ramWriteStatus() == ds1307_set_status_t::Done, "over 32 bytes, past 0x3F or empty: refused, nothing queued");
	check(rtc.writeRam(24, big, 32), "32 bytes ending at 0x3F taken");

	// A setTime() and a writeRam() together: the time goes first.
	chip.writes.clear();
	check(rtc.setTime(makeTime(2026, 10, 12, 1, 2, 3)), "setTime() with a RAM write waiting");
	run(rtc, chip, 5800, 150);
	check(chip.writes.size() == 7 + 32 && chip.writes[0].first == 0 && chip.writes[7].first == 0x08 + 24,
		"time written before the RAM");
	check(rtc.setStatus() == ds1307_set_status_t::Done && rtc.ramWriteStatus() == ds1307_set_status_t::Done, "both done");
}

int main() {
	std::printf("date helpers\n");
	{
		ds1307_time_t t = makeTime(2000, 1, 1, 0, 0, 0);
		check(ds1307_to_unix(t) == 946684800u, "2000-01-01 00:00:00 is 946684800");
		check(ds1307_to_unix(makeTime(2026, 10, 11, 0, 0, 0)) == 1791676800u, "2026-10-11 is 1791676800");
		check(ds1307_to_unix(makeTime(2024, 2, 29, 0, 0, 0)) == 1709164800u, "2024-02-29 is 1709164800");
		check(ds1307_to_unix(makeTime(2099, 12, 31, 23, 59, 59)) == 4102444799u, "2099-12-31 23:59:59 is 4102444799");
		check(ds1307_weekday(2000, 1, 1) == 6 && ds1307_weekday(2026, 10, 11) == 0 && ds1307_weekday(2024, 2, 29) == 4,
			"weekdays: Saturday, Sunday, Thursday");
		bool roundTrip = true, matchesCount = true;
		for (uint32_t s = 946684800u; s <= 4102444799u - 86400u * 7; s += 86400u * 7 + 3671u) {
			ds1307_time_t a; ds1307_from_unix(s, &a);
			if (!ds1307_valid(a) || ds1307_to_unix(a) != s || a.weekday != ds1307_weekday(a.year, a.month, a.day)) roundTrip = false;
			if (slowDays(a.year, a.month, a.day) != s / 86400u) matchesCount = false;
		}
		check(roundTrip, "from_unix and to_unix agree, every 7 days and a bit, 2000 to 2099");
		check(matchesCount, "and match counting the days one by one");
		check(!ds1307_valid(makeTime(1999, 12, 31, 0, 0, 0)) && !ds1307_valid(makeTime(2100, 1, 1, 0, 0, 0)),
			"years outside 2000..2099 refused");
		check(!ds1307_valid(makeTime(2025, 2, 29, 0, 0, 0)) && ds1307_valid(makeTime(2024, 2, 29, 0, 0, 0))
			&& !ds1307_valid(makeTime(2026, 4, 31, 0, 0, 0)) && !ds1307_valid(makeTime(2026, 13, 1, 0, 0, 0))
			&& !ds1307_valid(makeTime(2026, 1, 1, 24, 0, 0)) && !ds1307_valid(makeTime(2026, 1, 1, 0, 60, 0)),
			"Feb 29 only in leap years; 31 April, month 13, hour 24, minute 60 refused");
	}

	normalRun<MockBus>("ds1307<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("ds1307<LoopI2C>: itransport's I2CTransport");

	std::printf("setTime() refuses what is not a date\n");
	{
		MockChip chip;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		run(rtc, chip, 0, 100);
		check(!rtc.setTime(makeTime(2025, 2, 29, 0, 0, 0)) && rtc.setStatus() == ds1307_set_status_t::None,
			"2025-02-29 refused and nothing queued");
		run(rtc, chip, 100, 500);
		check(chip.timeWrites == 0, "nothing written");
	}

	std::printf("chip left in 12 hour mode\n");
	{
		MockChip chip; chip.twelveHour = true; chip.halted = false;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		const struct { uint32_t secOfDay; uint8_t hour; } cases[] = {{0, 0}, {11 * 3600, 11}, {12 * 3600, 12}, {23 * 3600 + 59 * 60, 23}};
		bool ok = true;
		uint32_t at = 0;
		for (auto& c : cases) {
			chip.base = 1791676800u + c.secOfDay; chip.setAtMs = at;
			rtc.readNow();
			ds1307_time_t t = {};
			run(rtc, chip, at, 200, &t);
			at += 200;
			if (t.hour != c.hour) ok = false;
		}
		check(ok, "12 AM -> 0, 11 AM -> 11, 12 PM -> 12, 11 PM -> 23");
	}

	std::printf("registers that are not a time\n");
	{
		MockChip chip; chip.garbage = true;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		ds1307_time_t t = makeTime(2001, 1, 1, 0, 0, 0);
		check(run(rtc, chip, 0, 3000, &t) == 0, "no time reported from junk BCD");
		check(!rtc.getTime(&t) && t.year == 2001, "getTime() false, t untouched");
		chip.garbage = false;
		check(run(rtc, chip, 3000, 1100) >= 1, "reads again once the registers are sane");
	}

	std::printf("readNow(): a read ahead of the period\n");
	{
		MockChip chip;
		ds1307_param_t param; param.period_ms = 10000;
		ds1307<MockBus> rtc(param, chip);
		run(rtc, chip, 0, 500);
		rtc.readNow();
		check(run(rtc, chip, 500, 150) == 1, "taken up within 150 ms");
		check(run(rtc, chip, 650, 5000) == 0, "then back to the period");
	}

	std::printf("device absent, then plugged in\n");
	{
		MockChip chip; chip.present = false;
		ds1307<LoopI2C> rtc(ds1307_param_t(), chip);
		check(run(rtc, chip, 0, 2000) == 0 && rtc.state() == ds1307_err_state, "no readings while absent");
		chip.present = true;
		check(run(rtc, chip, 2000, 2000) >= 1, "recovers by itself once the device answers");
	}

	std::printf("transfer that never completes\n");
	{
		MockChip chip;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		run(rtc, chip, 0, 1100);
		chip.stuck = true;
		ds1307_time_t t;
		run(rtc, chip, 1100, 1500);					// the next read, at about 2 s, sticks
		check(rtc.state() == ds1307_err_state && !rtc.getTime(&t), "gives up after the bus timeout; no time");
		chip.stuck = false;
		check(run(rtc, chip, 2600, 2000) >= 1, "recovers when the bus comes back");
	}

	std::printf("setTime() while the bus is stuck\n");
	{
		MockChip chip;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		run(rtc, chip, 0, 200);
		chip.stuck = true;
		rtc.readNow();
		run(rtc, chip, 200, 20);					// a read in flight, stuck
		rtc.setTime(makeTime(2026, 1, 2, 3, 4, 5));
		run(rtc, chip, 220, 1000);
		check(rtc.setStatus() == ds1307_set_status_t::Failed, "reported as failed");
		chip.stuck = false;
		run(rtc, chip, 1220, 3000);
		check(chip.timeWrites == 0 && rtc.setStatus() == ds1307_set_status_t::Failed,
			"and dropped, not written late after the back-off");
	}

	std::printf("RAM requests while the bus is stuck\n");
	{
		MockChip chip;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		run(rtc, chip, 0, 200);
		chip.stuck = true;
		const uint8_t b[2] = {1, 2};
		rtc.writeRam(0, b, 2);
		rtc.readRam();
		run(rtc, chip, 200, 1000);
		uint8_t ram[56];
		check(rtc.ramWriteStatus() == ds1307_set_status_t::Failed && rtc.ramReadStatus() == ds1307_set_status_t::Failed
			&& !rtc.getRam(ram), "both reported as failed");
		const int tries = chip.countReg(0x08);		// the stuck write itself reached the mock chip
		chip.stuck = false;
		run(rtc, chip, 1200, 3000);
		check(chip.countReg(0x08) == tries && rtc.ramWriteStatus() == ds1307_set_status_t::Failed, "and not retried");
		rtc.readRam();
		run(rtc, chip, 4200, 150);
		check(rtc.getRam(ram), "a new readRam() works once the bus is back");
	}

	std::printf("transport that cannot start a transfer\n");
	{
		MockChip chip;
		ds1307<MockBus> rtc(ds1307_param_t(), chip);
		run(rtc, chip, 0, 500);
		size_t before = chip.writes.size();
		chip.refuse = true;
		check(run(rtc, chip, 500, 2500) == 0 && chip.writes.size() == before, "nothing reaches the bus");
		chip.refuse = false;
		check(run(rtc, chip, 3000, 2000) >= 1, "recovers when the bus is free");
	}

	std::printf("tick counter rollover\n");
	{
		MockChip chip; chip.halted = false;
		ds1307<LoopI2C> rtc(ds1307_param_t(), chip);
		const uint32_t start = 0xFFFFFFFFu - 2500;	// wraps 2.5 s into the run
		chip.setAtMs = start;
		check(run(rtc, chip, start, 6000) == 6, "a read a second across the wrap");
	}

	std::printf("xds1307: sleep times under an OS\n");
	{
		MockChip chip;
		xds1307<MockBus> rtc(ds1307_param_t(), chip);
		uint32_t now = 0; int calls = 0, readings = 0; uint32_t longest = 0;
		g_delays.clear();
		while (now < 10000) {
			chip.now = now; g_slept = 0;
			rtc.main(now); ++calls;
			if (rtc.newData()) { ds1307_time_t t; if (rtc.getTime(&t)) ++readings; }
			now += g_slept + 1;
		}
		for (uint32_t d : g_delays) if (d > longest) longest = d;
		std::printf("        %d readings in 10 s from %d calls to main(), longest sleep %u ms\n", readings, calls, (unsigned)longest);
		check(readings >= 9, "still reads once a second");
		check(longest == 100, "never sleeps longer than 100 ms, so a setTime() is seen promptly");
		check(calls < 300, "wakes only when there is something to do");
	}

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
