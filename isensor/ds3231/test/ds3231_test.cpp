/*
 * ds3231_test.cpp
 *
 * Host test for ds3231<TTransport>. No hardware, HAL or RTOS needed:
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -Istub \
 *       -I../../../iTransport/itransport/inc -I../../inc \
 *       ds3231_test.cpp ../../../iTransport/itransport/src/BusTransport.cpp \
 *       ../../../iTransport/itransport/src/I2CTransport.cpp \
 *       ../../../iTransport/itransport/src/DebugLog.cpp -o ds3231_test
 *
 * The simulated chip's rules are from Maxim's DS3231 datasheet (19-5170,
 * Rev 10): the register map and its wrap after 12h, the power-on values
 * (time 2000-01-01 day 1, control 0x1C, status 0x88, temperature 0 C
 * until the first conversion: here at once), the alarm masks (Table 2),
 * A1F/A2F cleared by 0 and kept by 1 (OSF the same, assumed), a
 * conversion every 64 s, CONV held until its conversion ends with BSY
 * rising about 2 ms after it, and CONV ignored during a conversion.
 * How long a conversion takes (200 ms here) is a guess.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include <utility>
#include "I2CTransport.h"
#include "xds3231.h"	// pulls in ds3231.h. stub/cmsis_os2.h stands in for the RTOS

using namespace DS3231;

uint32_t g_slept = 0;						// set by the stub osDelay()
std::vector<uint32_t> g_delays;

static uint8_t bcd(uint8_t v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static uint8_t unbcd(uint8_t v) { return (uint8_t)((v >> 4) * 10 + (v & 0x0F)); }

// Days since 1970 by counting, independent of RtcDate.h's arithmetic.
static bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static uint32_t slowDays(int y, int m, int d) {
	static const int md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	uint32_t days = 0;
	for (int yy = 1970; yy < y; ++yy) days += leap(yy) ? 366 : 365;
	for (int mm = 1; mm < m; ++mm) days += md[mm - 1] + ((mm == 2 && leap(y)) ? 1 : 0);
	return days + (uint32_t)(d - 1);
}
struct Civil { int y, mo, d, h, mi, s, wd; };
static Civil civil(uint32_t t) {
	static const uint32_t md[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
	Civil c;
	uint32_t days = t / 86400u, secs = t % 86400u;
	c.wd = (int)((days + 4) % 7);
	int y = 1970; for (;;) { uint32_t n = leap(y) ? 366 : 365; if (days < n) break; days -= n; ++y; }
	int mo = 1; for (;;) { uint32_t n = md[mo - 1] + ((mo == 2 && leap(y)) ? 1 : 0); if (days < n) break; days -= n; ++mo; }
	c.y = y; c.mo = mo; c.d = (int)days + 1;
	c.h = (int)(secs / 3600); c.mi = (int)(secs / 60 % 60); c.s = (int)(secs % 60);
	return c;
}

// ---- simulated DS3231 ----
struct MockChip {
	uint8_t reg[0x13] = {0};
	uint32_t now = 0;						// the test's clock, ms
	bool present = true;
	bool stuck = false;						// transfers never complete
	bool refuse = false;					// transport cannot start a transfer
	bool twelveHour = false;				// show hours in 12 hour mode
	bool garbage = false;					// time registers read as junk
	double tempC = 24.75;					// what a conversion measures
	uint32_t base = 946684800;				// 2000-01-01 00:00:00 at power-on
	uint32_t setAtMs = 0;
	uint32_t lastSecond = 946684800;		// alarms checked up to here
	uint32_t convEndMs = 0, bsyAtMs = 0;
	bool converting = false, userConv = false;
	int convIgnored = 0;					// CONV written while a conversion ran
	uint32_t lastAutoConvMs = 0;
	int timeWrites = 0, convs = 0;
	bool intLowSeen = false;				// INT/SQW driven low at some point
	std::vector<std::pair<uint8_t,uint8_t>> writes;

	MockChip() { powerOn(); }
	void powerOn() {
		for (auto& r : reg) r = 0;
		reg[0x03] = 1;						// day of the week 01
		reg[0x0E] = 0x1C;					// RS2, RS1, INTCN
		reg[0x0F] = 0x88;					// OSF, EN32kHz
		converting = false;
		base = 946684800; setAtMs = now; lastSecond = base;
		putTemp();
	}
	uint32_t current() const { return base + (now - setAtMs) / 1000; }
	void putTemp() {
		const int q = (int)std::lround(tempC * 4);		// quarters, 10 bit two's complement
		const uint16_t v = (uint16_t)(q & 0x3FF);
		reg[0x11] = (uint8_t)(v >> 2);
		reg[0x12] = (uint8_t)((v & 3) << 6);
	}
	bool intLow() const {
		const uint8_t c = reg[0x0E], s = reg[0x0F];
		return (c & 0x04) && (((c & 1) && (s & 1)) || ((c & 2) && (s & 2)));
	}
	// The alarm registers against one second of time
	bool matches(int n, uint32_t t) const {
		const Civil c = civil(t);
		const uint8_t* a = &reg[n == 1 ? 0x07 : 0x0B];
		uint8_t sec = 0, m1 = 1;
		if (n == 1) { sec = a[0]; m1 = (sec >> 7) & 1; ++a; }
		const uint8_t mi = a[0], h = a[1], dd = a[2];
		const int m2 = mi >> 7, m3 = h >> 7, m4 = dd >> 7;
		const int s = n == 1 ? unbcd(sec & 0x7F) : 0;
		if (n == 1 && m1 && m2 && m3 && m4) return true;		// every second
		if (!m1 || n == 2) { if (c.s != s) return false; }
		if (n == 2 && m2 && m3 && m4) return true;				// every minute, at :00
		if (!m2 && c.mi != unbcd(mi & 0x7F)) return false;
		if (!m3 && c.h != unbcd(h & 0x3F)) return false;
		if (!m4) {
			if (dd & 0x40) { if (c.wd + 1 != unbcd(dd & 0x0F)) return false; }
			else if (c.d != unbcd(dd & 0x3F)) return false;
		}
		return (n == 1 && m1) ? false : true;	// A1 with M1 but not all: a mask the chip doesn't have
	}
	// Time moves on: alarms each second, conversions
	void tick() {
		const uint32_t cur = current();
		while (lastSecond < cur) {
			++lastSecond;
			if (matches(1, lastSecond)) reg[0x0F] |= 0x01;
			if (matches(2, lastSecond)) reg[0x0F] |= 0x02;
		}
		if (!converting && now - lastAutoConvMs >= 64000) { lastAutoConvMs = now; startConv(); }
		if (converting && (int32_t)(now - bsyAtMs) >= 0) reg[0x0F] |= 0x04;
		if (converting && (int32_t)(now - convEndMs) >= 0) {
			converting = false; userConv = false; reg[0x0F] &= (uint8_t)~0x04; reg[0x0E] &= (uint8_t)~0x20; putTemp();
		}
		if (intLow()) intLowSeen = true;
	}
	// The chip's own conversion: BSY at once. A user's (CONV): BSY about 2 ms later.
	void startConv(bool user = false) {
		converting = true; userConv = user; ++convs; convEndMs = now + 200;
		bsyAtMs = user ? now + 2 : now;
		if (!user) reg[0x0F] |= 0x04;
	}

	void write(uint8_t r, uint8_t v) {
		tick();
		writes.push_back({r, v});
		r = (uint8_t)(r % 0x13);
		if (r == 0x0F) {
			uint8_t s = reg[0x0F];
			for (uint8_t b : {(uint8_t)0x80, (uint8_t)0x02, (uint8_t)0x01}) if (!(v & b)) s &= (uint8_t)~b;	// 0 clears, 1 keeps
			s = (uint8_t)((s & ~0x08) | (v & 0x08));							// EN32kHz as written
			reg[0x0F] = s;
		} else if (r == 0x0E) {
			const bool convHeld = userConv && converting;	// CONV stays 1 until its conversion ends
			reg[0x0E] = (uint8_t)(v | (convHeld ? 0x20 : 0));
			if (v & 0x20) { if (converting) ++convIgnored; else startConv(true); }
		} else if (r == 0x11 || r == 0x12) {
			// read-only
		} else {
			reg[r] = v;
		}
		if (intLow()) intLowSeen = true;
	}
	void endWrite(uint8_t first, uint8_t len) {
		if (first <= 6 && first + len > 0 && first == 0) {		// the time written (from the seconds)
			++timeWrites;
			const int y = 2000 + unbcd(reg[6]), mo = unbcd(reg[5] & 0x1F), d = unbcd(reg[4] & 0x3F);
			const int h = unbcd(reg[2] & 0x3F), mi = unbcd(reg[1] & 0x7F), s = unbcd(reg[0] & 0x7F);
			base = slowDays(y, mo, d) * 86400u + h * 3600u + mi * 60u + s;
			setAtMs = now; lastSecond = base;
		}
	}
	uint8_t read(uint8_t r) {
		tick();
		r = (uint8_t)(r % 0x13);				// the pointer wraps after 0x12
		if (r > 6) return reg[r];
		if (garbage) { static const uint8_t junk[7] = {0x7A, 0x5F, 0x3F, 0x00, 0x00, 0x00, 0xFA}; return junk[r]; }
		const Civil c = civil(current());
		switch (r) {
		case 0: return bcd((uint8_t)c.s);
		case 1: return bcd((uint8_t)c.mi);
		case 2:
			if (twelveHour) { int h12 = c.h % 12 == 0 ? 12 : c.h % 12; return (uint8_t)(0x40 | (c.h >= 12 ? 0x20 : 0) | bcd((uint8_t)h12)); }
			return bcd((uint8_t)c.h);
		case 3: return reg[3];
		case 4: return bcd((uint8_t)c.d);
		case 5: return bcd((uint8_t)c.mo);
		default: return bcd((uint8_t)(c.y - 2000));
		}
	}
	int countReg(uint8_t r) const { int n = 0; for (auto& w : writes) if (w.first == r) ++n; return n; }
	int lastWrite(uint8_t r) const { int v = -1; for (auto& w : writes) if (w.first == r) v = w.second; return v; }
};

// ---- transport 1: a bare ISensorTransport whose transfers take time ----
class MockBus : public ISensorTransport {
public:
	explicit MockBus(MockChip& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.present;
		if (chip.present) { for (uint8_t i = 0; i < len; ++i) chip.write((uint8_t)(r + i), buf[i]); chip.endWrite(r, len); }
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
	explicit LoopI2C(MockChip& c) : I2CTransport(&g_i2cBus, DS3231_ADDR, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.present) { for (uint16_t i = 0; i < size; ++i) chip.write((uint8_t)(reg + i), p[i]); chip.endWrite(reg, (uint8_t)size); }
		BusTransport::onTransferComplete(&g_i2cBus, !chip.present);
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

struct Seen { int readings = 0; int fired[2] = {0, 0}; rtc_time_t last = {}; std::vector<uint32_t> at; };

// Runs main() once per ms, like a bare metal loop.
template <typename TRtc>
Seen run(TRtc& rtc, MockChip& chip, uint32_t start, uint32_t ms) {
	Seen s;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		rtc.main(chip.now);
		if (rtc.newData()) {
			rtc_time_t t;
			if (rtc.getTime(&t)) { ++s.readings; s.last = t; s.at.push_back(chip.now); }
		}
		for (int n = 1; n <= 2; ++n) if (rtc.alarmFired((uint8_t)n)) ++s.fired[n - 1];
	}
	return s;
}

static rtc_time_t makeTime(uint16_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s) {
	rtc_time_t t = {};
	t.year = y; t.month = mo; t.day = d; t.hour = h; t.minute = mi; t.second = s;
	return t;
}
static bool same(const rtc_time_t& a, const rtc_time_t& b) {
	return a.year == b.year && a.month == b.month && a.day == b.day
		&& a.hour == b.hour && a.minute == b.minute && a.second == b.second;
}

template <typename TTransport>
void normalRun(const char* name) {
	std::printf("%s\n", name);
	MockChip chip;
	ds3231<TTransport> rtc(ds3231_param_t(), chip);
	rtc_time_t t = {};
	check(!rtc.getTime(&t) && !rtc.timeValid() && std::isnan(rtc.getTemperature()), "no time or temperature before the first read");

	Seen s = run(rtc, chip, 0, 2500);
	check(s.readings == 3, "a read at once, then one a second");
	check(chip.lastWrite(0x0E) == 0x04, "control: oscillator on, alarm interrupt (INTCN), alarms off (0x04)");
	check(chip.lastWrite(0x0F) == 0x80, "status: 32kHz off, OSF kept, stale alarm flags cleared (0x80)");
	check((chip.reg[0x0F] & 0x80) && !rtc.timeValid(), "a new chip's OSF: the time isn't valid");
	check(s.last.year == 2000 && s.last.month == 1 && s.last.day == 1, "but it is still read: 2000-01-01");
	check(std::fabs(rtc.getTemperature() - 24.75f) < 1e-6, "temperature 24.75 C");

	const rtc_time_t want = makeTime(2026, 10, 24, 14, 5, 30);
	check(rtc.setTime(want) && rtc.setStatus() == ds3231_set_status_t::Pending, "setTime() queued");
	s = run(rtc, chip, 2500, 50);
	check(chip.timeWrites == 1 && rtc.setStatus() == ds3231_set_status_t::Done, "the seven registers written in one transfer");
	check(chip.reg[0x03] == 7, "day of the week: Saturday, written 7 (1 Sunday)");
	check(!(chip.reg[0x0F] & 0x80) && chip.lastWrite(0x0F) == 0x03, "then OSF cleared (status 0x03: the alarm flags written 1, kept)");
	check(s.readings == 1 && same(s.last, want) && s.last.weekday == 6 && rtc.timeValid(), "read back at once: the time, Saturday, valid");
	s = run(rtc, chip, 2550, 66000);
	const rtc_time_t later = makeTime(2026, 10, 24, 14, 6, 36);
	check(same(s.last, later), "66 s later: 14:06:36");
	bool even = s.at.size() > 2;
	for (size_t i = 1; i < s.at.size(); ++i) if (s.at[i] - s.at[i - 1] != 1000) even = false;
	check(even, "a read every 1000 ms exactly (start to start)");
	check(chip.convs >= 1, "the chip's own conversion every 64 s");
}

int main() {
	normalRun<MockBus>("ds3231<MockBus>: bare ISensorTransport, asynchronous");
	normalRun<LoopI2C>("ds3231<LoopI2C>: itransport's I2CTransport");

	std::printf("temperature and 12 hour mode\n");
	{
		MockChip chip; chip.tempC = -10.25; chip.putTemp(); chip.twelveHour = true;
		ds3231<LoopI2C> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 100);
		check(chip.reg[0x11] == 0xF5 && chip.reg[0x12] == 0xC0, "-10.25 C on the chip: 0xF5 0xC0");
		check(std::fabs(rtc.getTemperature() - (-10.25f)) < 1e-6, "read as -10.25 C");
		rtc.setTime(makeTime(2026, 1, 1, 23, 59, 58));
		Seen s = run(rtc, chip, 100, 50);
		check(s.last.hour == 23 && s.last.minute == 59, "11 PM in 12 hour mode read as 23:59");
		s = run(rtc, chip, 150, 2000);
		check(s.last.year == 2026 && s.last.day == 2 && s.last.hour == 0, "12 AM read as 00 (the next day)");
	}

	std::printf("square wave and 32 kHz\n");
	{
		struct Case { ds3231_sqw_t sqw; bool bb; bool k32; uint8_t ctrl; uint8_t status; const char* what; };
		const Case cases[] = {
			{ds3231_sqw_t::Hz1, false, false, 0x00, 0x80, "1 Hz: INTCN 0, RS 00 (0x00)"},
			{ds3231_sqw_t::Hz1024, false, false, 0x08, 0x80, "1.024 kHz: RS 01 (0x08)"},
			{ds3231_sqw_t::Hz4096, false, false, 0x10, 0x80, "4.096 kHz: RS 10 (0x10)"},
			{ds3231_sqw_t::Hz8192, true, true, 0x58, 0x88, "8.192 kHz on battery, 32kHz on (0x58, status 0x88)"},
		};
		for (const Case& c : cases) {
			MockChip chip;
			ds3231_param_t p; p.sqw = c.sqw; p.sqwOnBattery = c.bb; p.out32kHz = c.k32;
			ds3231<MockBus> rtc(p, chip);
			run(rtc, chip, 0, 50);
			check(chip.lastWrite(0x0E) == c.ctrl && chip.lastWrite(0x0F) == c.status, c.what);
		}
	}

	std::printf("alarms\n");
	{
		uint8_t r[4];
		ds3231_alarm_t a;
		a.match = ds3231_alarm_match_t::EverySecond;
		check(ds3231_encode_alarm(1, a, r) && r[0] == 0x80 && r[1] == 0x80 && r[2] == 0x80 && r[3] == 0x81,
			  "alarm 1 every second: all four masks set");
		check(!ds3231_encode_alarm(2, a, r), "alarm 2 can't fire every second");
		a.match = ds3231_alarm_match_t::Second;
		check(!ds3231_encode_alarm(2, a, r), "nor match seconds");
		a.match = ds3231_alarm_match_t::Weekday; a.day = 1; a.hour = 7; a.minute = 30; a.second = 15;
		check(ds3231_encode_alarm(1, a, r) && r[0] == 0x15 && r[1] == 0x30 && r[2] == 0x07 && r[3] == 0x42,
			  "Monday 07:30:15: no masks, DY/DT set, day 2");
		check(ds3231_encode_alarm(2, a, r) && r[0] == 0x30 && r[1] == 0x07 && r[2] == 0x42, "alarm 2 the same without seconds");
		a.day = 7; check(!ds3231_encode_alarm(1, a, r), "weekday 7 refused");
		a.match = ds3231_alarm_match_t::Date; a.day = 0; check(!ds3231_encode_alarm(1, a, r), "date 0 refused");
		a.day = 31; a.hour = 24; check(!ds3231_encode_alarm(1, a, r), "hour 24 refused");
		check(!ds3231_encode_alarm(3, ds3231_alarm_t(), r), "there is no alarm 3");
	}
	{
		MockChip chip;
		ds3231<LoopI2C> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 50);
		rtc.setTime(makeTime(2026, 10, 24, 14, 5, 0));
		ds3231_alarm_t a1; a1.match = ds3231_alarm_match_t::Second; a1.second = 30;
		ds3231_alarm_t a2; a2.match = ds3231_alarm_match_t::EveryMinute;
		check(rtc.setAlarm(1, a1) && rtc.setAlarm(2, a2), "alarm 1 at :30 of every minute, alarm 2 every minute");
		Seen s = run(rtc, chip, 50, 100);
		check(chip.reg[0x07] == 0x30 && chip.reg[0x08] == 0x80 && chip.reg[0x09] == 0x80 && chip.reg[0x0A] == 0x81,
			  "alarm 1 registers: seconds 30, the rest masked (day 1 under its mask)");
		check(chip.reg[0x0B] == 0x80 && chip.reg[0x0C] == 0x80 && chip.reg[0x0D] == 0x81, "alarm 2 registers: all masked");
		check(chip.reg[0x0E] == 0x07, "control: INTCN, A2IE, A1IE (0x07)");
		s = run(rtc, chip, 150, 150000);		// 14:05:00 .. 14:07:30
		check(s.fired[0] == 3 && s.fired[1] == 2, "alarm 1 three times (:30), alarm 2 twice (:00)");
		check((chip.reg[0x0F] & 0x03) == 0, "each flag cleared on the chip after it was seen");
		check(chip.intLowSeen, "INT/SQW went low (an enabled alarm's flag, INTCN)");
		rtc.disableAlarm(1);
		s = run(rtc, chip, 150150, 61000);
		check(s.fired[0] == 0 && s.fired[1] == 1, "alarm 1 disabled: no longer reported; alarm 2 still is");
		check(chip.reg[0x0E] == 0x06, "control: A1IE off (0x06)");
		check(rtc.reconfigs() == 0, "no reconfiguration counted for the driver's own changes");
	}
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 50);
		chip.reg[0x0F] |= 0x02;					// alarm 2 (disabled) matched at some time
		ds3231_alarm_t a1; a1.match = ds3231_alarm_match_t::Hour; a1.hour = 3;
		rtc.setAlarm(1, a1);
		run(rtc, chip, 50, 50);
		check((chip.reg[0x0F] & 0x02) && chip.lastWrite(0x0F) == 0x82, "clearing alarm 1's flag leaves alarm 2's (status 0x82)");
		rtc.setTime(makeTime(2026, 10, 24, 2, 59, 59));
		Seen s = run(rtc, chip, 100, 3000);
		check(s.fired[0] == 1, "alarm 1 at 03:00:00 (Hour match)");
		chip.reg[0x0F] |= 0x80;					// the oscillator stopped meanwhile
		s = run(rtc, chip, 3100, 1100);
		check(!rtc.timeValid() && s.readings >= 1, "OSF seen while running: the time isn't valid any more");
	}

	std::printf("aging offset\n");
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 50);
		const int convs = chip.convs;
		rtc.setAging(-5);
		run(rtc, chip, 50, 1100);
		int8_t aging = 0;
		check(chip.reg[0x10] == 0xFB && rtc.getAging(&aging) && aging == -5, "written 0xFB and read back -5");
		bool sawConv = false; for (auto& w : chip.writes) if (w.first == 0x0E && w.second == 0x24) sawConv = true;
		check(sawConv && chip.convs == convs + 1, "then a conversion asked for (control with CONV, 0x24), and it ran");
		chip.startConv();						// a conversion running across the next read
		chip.convEndMs = chip.now + 100000;
		run(rtc, chip, 1150, 1100);			// that read sees BSY
		const int writesBefore = chip.countReg(0x0E);
		rtc.setAging(3);
		run(rtc, chip, 2250, 50);
		check(chip.reg[0x10] == 3 && chip.countReg(0x0E) == writesBefore, "while BSY: aging written, no CONV");
	}

	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 1100);
		const int convs = chip.convs;
		rtc.setAging(-5);
		uint32_t now = 1100;
		while (!chip.converting) { chip.now = now; rtc.main(now); ++now; }	// its CONV just written
		rtc.setAging(7);						// BSY not up yet; CONV is
		run(rtc, chip, now, 2500);
		int8_t aging = 0;
		check(chip.convIgnored == 0, "a second aging change during the conversion: no CONV written into it");
		check(chip.convs == convs + 2 && chip.reg[0x10] == 7 && rtc.getAging(&aging) && aging == 7,
			  "its own conversion once the first finished (seen by a read): both applied");
	}

	std::printf("the chip reset behind the driver's back\n");
	{
		MockChip chip;
		ds3231_param_t p; p.sqw = ds3231_sqw_t::Hz1;
		ds3231<LoopI2C> rtc(p, chip);
		run(rtc, chip, 0, 50);
		rtc.setTime(makeTime(2026, 10, 24, 12, 0, 0));
		run(rtc, chip, 50, 2000);
		check(rtc.timeValid() && rtc.reconfigs() == 0, "set and valid");
		chip.powerOn();						// power lost, no battery: reset values
		Seen s = run(rtc, chip, 2050, 2100);
		check(rtc.reconfigs() == 2, "control and the 32kHz enable found changed: both written again");
		check(chip.reg[0x0E] == 0x00 && !(chip.reg[0x0F] & 0x08), "1 Hz square wave and 32kHz off again");
		check(!rtc.timeValid() && s.last.year == 2000, "OSF set: the time (2000 again) isn't valid");
	}

	std::printf("garbage, absent, stuck, refused\n");
	{
		MockChip chip; chip.garbage = true;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		Seen s = run(rtc, chip, 0, 2500);
		rtc_time_t t;
		check(s.readings == 0 && !rtc.getTime(&t), "junk in the time registers: no time reported");
		check(std::fabs(rtc.getTemperature() - 24.75f) < 1e-6, "the temperature still is");
	}
	{
		MockChip chip; chip.present = false;
		ds3231<LoopI2C> rtc(ds3231_param_t(), chip);
		check(run(rtc, chip, 0, 3000).readings == 0 && chip.writes.empty(), "absent: nothing read, nothing written");
		chip.present = true;
		check(run(rtc, chip, 3000, 2000).readings >= 1, "plugged in: reads by itself");
	}
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 1500);
		chip.stuck = true;
		rtc.setTime(makeTime(2026, 10, 24, 12, 0, 0));
		run(rtc, chip, 1500, 1000);
		check(rtc.state() == ds3231_err_state || rtc.state() == ds3231_init_state, "a stuck transfer: the error state");
		check(rtc.setStatus() == ds3231_set_status_t::Failed, "the time set meanwhile failed, not written late");
		chip.stuck = false;
		const int writesBefore = chip.timeWrites;	// the simulated bus applied the one in flight when it stuck
		Seen s = run(rtc, chip, 2500, 3000);
		check(s.readings >= 1 && chip.timeWrites == writesBefore, "recovers, and the stale time isn't written again");
		check(!rtc.timeValid(), "OSF wasn't cleared either");
	}
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 500);
		const size_t before = chip.writes.size();
		chip.refuse = true;
		check(run(rtc, chip, 500, 3000).readings == 0 && chip.writes.size() == before, "refused: nothing reaches the bus");
		chip.refuse = false;
		check(run(rtc, chip, 3500, 3000).readings >= 1, "recovers when the bus is free");
	}

	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 1500);
		chip.refuse = true;					// the bus refuses before the time can be written
		rtc.setTime(makeTime(2026, 10, 24, 12, 0, 0));
		run(rtc, chip, 1500, 1000);
		check(rtc.setStatus() == ds3231_set_status_t::Failed, "a time waiting when the bus refused: Failed");
		chip.refuse = false;
		run(rtc, chip, 2500, 3000);
		check(chip.timeWrites == 0 && !rtc.timeValid(), "and never written late (nor OSF cleared)");
	}

	std::printf("a setAlarm() while a read is in flight\n");
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 1500);
		uint32_t now = 1500;
		while (rtc.state() != ds3231_wait_read_state) { chip.now = now; rtc.main(now); ++now; }
		ds3231_alarm_t a; a.match = ds3231_alarm_match_t::Minute;
		rtc.setAlarm(2, a);						// control will change: the read in flight has the old one
		run(rtc, chip, now, 2000);
		check(rtc.reconfigs() == 0 && chip.reg[0x0E] == 0x06, "written, and not counted as a reconfiguration");
	}

	std::printf("a second setTime() while the first is in flight\n");
	{
		MockChip chip;
		ds3231<MockBus> rtc(ds3231_param_t(), chip);
		run(rtc, chip, 0, 50);
		rtc.setTime(makeTime(2026, 1, 1, 0, 0, 0));
		chip.now = 50; rtc.main(50);			// pickOp
		chip.now = 51; rtc.main(51);			// the write is issued
		rtc.setTime(makeTime(2027, 6, 15, 8, 30, 0));
		Seen s = run(rtc, chip, 52, 100);
		check(chip.timeWrites == 2 && same(s.last, makeTime(2027, 6, 15, 8, 30, 0)), "both written, the newer last");
	}

	std::printf("tick counter rollover\n");
	{
		MockChip chip;
		const uint32_t start = 0xFFFFFFFFu - 2500;
		chip.now = start; chip.setAtMs = start; chip.lastAutoConvMs = start;
		ds3231<LoopI2C> rtc(ds3231_param_t(), chip);
		Seen s = run(rtc, chip, start, 6000);
		bool even = s.at.size() >= 5;
		for (size_t i = 1; i < s.at.size(); ++i) if (s.at[i] - s.at[i - 1] != 1000) even = false;
		check(even, "a read every 1000 ms across the wrap");
	}

	std::printf("xds3231: sleep times under an OS\n");
	{
		MockChip chip;
		ds3231<MockBus>* unused = nullptr; (void)unused;
		xds3231<MockBus> rtc(ds3231_param_t(), chip);
		uint32_t now = 0; int calls = 0, readings = 0; uint32_t longest = 0;
		g_delays.clear();
		while (now < 10000) {
			chip.now = now; g_slept = 0;
			rtc.main(now); ++calls;
			if (rtc.newData()) { rtc_time_t t; if (rtc.getTime(&t)) ++readings; }
			now += g_slept + 1;
		}
		for (uint32_t d : g_delays) if (d > longest) longest = d;
		std::printf("        %d readings in 10 s from %d calls to main(), longest sleep %u ms\n", readings, calls, (unsigned)longest);
		check(readings == 10, "a read a second");
		check(longest == ds3231_request_poll_ms, "never sleeps more than 100 ms (requests seen promptly)");
		check(calls < 200, "wakes only when there is something to do");
	}

	std::printf("telling a DS3231 from a DS1307 (registers 0x0E..0x12)\n");
	{
		MockChip chip;
		uint8_t r[5];
		for (int i = 0; i < 5; ++i) r[i] = chip.read((uint8_t)(0x0E + i));
		check(ds3231_probe_regs(r), "a DS3231's registers pass");
		const uint8_t ram1[5] = {0x12, 0x34, 0x56, 0x78, 0x9A};
		const uint8_t ram2[5] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
		const uint8_t hot[5] = {0x1C, 0x88, 0x00, 100, 0x00};
		check(!ds3231_probe_regs(ram1) && !ds3231_probe_regs(ram2), "DS1307 RAM patterns fail");
		check(!ds3231_probe_regs(hot), "a temperature of 100 C fails");
		const uint8_t zero[5] = {0, 0, 0, 0, 0};
		check(ds3231_probe_regs(zero), "RAM of zeros passes (why the bring-up also checks the pointer's wrap)");
		check(chip.read(0x13) == chip.read(0x00), "the simulated pointer wraps after 0x12 (general knowledge)");
	}

	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
