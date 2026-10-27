// Host test for RainAccumulator, the gateway's last hour and today from a
// node's tip totals: steady rain, lost reports, long silences, local
// midnight with a fixed offset and with daylight saving, a node that
// starts over, the gateway's clock going back. Expected figures are
// worked out from the tips' times independently of the class.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I../inc rain_accumulator_test.cpp ../src/RainAccumulator.cpp -o rain_accumulator_test
#include <cstdio>
#include <vector>
#include "RainAccumulator.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace rain;

static const uint32_t kDay = 1792972800u;      // 2026-10-26T00:00:00Z
static const int32_t kCdt = -5 * 3600;         // US Central daylight time

// A node: tips at given times; its total at t.
struct Rain {
	std::vector<uint32_t> tips;
	uint32_t base = 1000;
	uint32_t totalAt(uint32_t t) const {
		uint32_t n = base;
		for (uint32_t x : tips) if (x <= t) ++n;
		return n;
	}
	uint32_t between(uint32_t from, uint32_t to) const {   // (from, to]
		uint32_t n = 0;
		for (uint32_t x : tips) if (x > from && x <= to) ++n;
		return n;
	}
};

static void testSteady() {
	// 2"/hr from 10:00 to 13:00 local (a tip every 18 s), reports every 60 s.
	RainAccumulator acc(kCdt);
	Rain r;
	const uint32_t start = kDay + 15 * 3600;        // 10:00 CDT
	for (uint32_t t = start + 18; t <= start + 3 * 3600; t += 18) r.tips.push_back(t);
	acc.ingest(r.totalAt(start - 7200), start - 7200);   // first heard at 08:00 (nothing counted for it)
	CHECK(!acc.hourValid(start - 7200));              // not until an hour of reports
	CHECK(!acc.dayValid(start - 7200));               // the day began before we heard the node
	const uint32_t at = start + 3 * 3600;
	for (uint32_t t = start - 7200 + 60; t <= at; t += 60) acc.ingest(r.totalAt(t), t);
	CHECK(acc.hourValid(at));
	CHECK(acc.lastHourTips(at) == r.between(at - 3600, at));   // the reports heard in the 60 minutes up to this one
	CHECK(acc.lastHourTips(at) == 200);               // 2.00"
	CHECK(acc.lastHourTips(at + 59) == 200);          // the same minute
	CHECK(acc.lastHourTips(at + 60) == 200 - r.between(at - 3600, at - 3540));   // the oldest minute dropped
	for (uint32_t t = at + 60; t <= start + 4 * 3600; t += 60) acc.ingest(r.totalAt(t), t);
	CHECK(acc.lastHourTips(start + 4 * 3600) == 0);   // an hour after it stopped
	CHECK(acc.todayTips(start + 4 * 3600) == 600);    // 6.00"
	CHECK(!acc.dayValid(start + 4 * 3600));            // still: we didn't hear the start of the day
	CHECK(acc.reports() > 300 && acc.resets() == 0 && acc.gaps() == 0);
	CHECK(acc.fresh(start + 4 * 3600 + 1800));
	CHECK(!acc.fresh(start + 4 * 3600 + 1801));
	CHECK(!acc.hourValid(start + 4 * 3600 + 1801));   // stale: leave it out
}

static void testMidnight() {
	// Reports every 60 s through local midnight (05:00Z), rain on both sides.
	RainAccumulator acc(kCdt);
	Rain r;
	const uint32_t mid = kDay + 5 * 3600;            // 00:00 CDT on the 26th
	for (uint32_t t = mid - 1800; t < mid + 1800; t += 36) r.tips.push_back(t);
	for (uint32_t t = mid - 86400 + 60; t <= mid + 900; t += 60) acc.ingest(r.totalAt(t), t);
	CHECK(acc.lastHourTips(mid + 900) == r.between(mid + 900 - 3600, mid + 900));   // the hour spans midnight
	CHECK(acc.lastHourTips(mid + 900) == 76);
	for (uint32_t t = mid + 960; t <= mid + 3600; t += 60) acc.ingest(r.totalAt(t), t);
	CHECK(acc.localDay(mid - 1) + 1 == acc.localDay(mid));
	CHECK(acc.dayValid(mid + 3600));                  // heard all of the 26th so far
	// The report heard at midnight carries the minute before it into the
	// new day (the accuracy is one report interval).
	CHECK(acc.todayTips(mid + 3600) == r.between(mid - 60, mid + 3600));
	CHECK(acc.todayTips(mid + 3600) == 51);
	// Yesterday's figure is gone once it is today.
	CHECK(acc.todayTips(mid - 1) == 0);
	// Daylight saving through an offset function: 2026-11-01 07:00Z is
	// 02:00 CDT -> 01:00 CST (US rule, general knowledge).
	struct Tz { static int32_t off(uint32_t u, void*) { return u < 1793516400u ? -5 * 3600 : -6 * 3600; } };
	RainAccumulator dst;
	dst.setOffsetFn(&Tz::off, nullptr);
	CHECK(dst.localDay(1793516400u - 1) == dst.localDay(1793516400u));   // the same day either side
	CHECK(dst.localDay(1793516400u + 22 * 3600 - 1) == dst.localDay(1793516400u));     // 23:59:59 CST
	CHECK(dst.localDay(1793516400u + 23 * 3600) == dst.localDay(1793516400u) + 1);     // 00:00 CST
}

static void testLostAndGaps() {
	RainAccumulator acc(0);
	Rain r;
	const uint32_t t0 = kDay + 3600;
	for (uint32_t t = t0; t < t0 + 6 * 3600; t += 30) r.tips.push_back(t);   // 1.20"/hr, all of it
	acc.ingest(r.totalAt(t0 - 3600), t0 - 3600);
	for (uint32_t t = t0 - 3600 + 60; t <= t0 + 3600; t += 60) {
		if ((t / 60) % 3 == 1) continue;              // a third of the reports lost
		acc.ingest(r.totalAt(t), t);
	}
	// Nothing lost in the day's total; the hour within a report interval.
	CHECK(acc.todayTips(t0 + 3600) == r.between(t0 - 3600, t0 + 3600));
	const uint32_t h = acc.lastHourTips(t0 + 3600);
	CHECK(h >= 116 && h <= 124);
	CHECK(acc.hourValid(t0 + 3600));
	// The gateway hears nothing for 2 hours, then again.
	const uint32_t back = t0 + 3 * 3600;
	acc.ingest(r.totalAt(back), back);
	CHECK(acc.gaps() == 1);
	CHECK(!acc.hourValid(back));                     // 2 hours of rain can't be put in the last hour
	CHECK(acc.lastHourTips(back) == 0);
	CHECK(acc.todayTips(back) == r.between(t0 - 3600, back));   // but it was today's
	for (uint32_t t = back + 60; t <= back + 3600; t += 60) acc.ingest(r.totalAt(t), t);
	CHECK(acc.hourValid(back + 3600));
	CHECK(acc.lastHourTips(back + 3600) == 120);
	CHECK(acc.todayTips(back + 3600) == r.between(t0 - 3600, back + 3600));
	// A silence across midnight: the new day can't be split, so it's invalid.
	RainAccumulator m(0);
	m.ingest(5000, kDay - 600);
	m.ingest(5001, kDay - 540);
	m.ingest(5100, kDay + 3000);                     // 59 minutes after midnight, after 59 silent
	CHECK(m.gaps() == 1 && !m.dayValid(kDay + 3000) && m.todayTips(kDay + 3000) == 0);
	m.ingest(5105, kDay + 3060);
	CHECK(!m.dayValid(kDay + 3060) && m.todayTips(kDay + 3060) == 5);
	CHECK(m.dayValid(kDay + 86400 + 60) == false);  // stale by then
	m.ingest(5105, kDay + 86400 + 30);              // after the next midnight, heard again...
	CHECK(m.gaps() == 2 && !m.dayValid(kDay + 86400 + 30));
}

static void testResets() {
	RainAccumulator acc(0);
	acc.ingest(500, kDay);
	acc.ingest(510, kDay + 60);
	acc.ingest(3, kDay + 120);                       // the node started over
	CHECK(acc.resets() == 1);
	acc.ingest(5, kDay + 180);
	CHECK(acc.todayTips(kDay + 180) == 12);          // 10 + nothing for the reset + 2
	acc.ingest(5 + 6000, kDay + 240);                // a 60" jump in a minute: not rain
	CHECK(acc.resets() == 2);
	CHECK(acc.todayTips(kDay + 240) == 12);
	acc.ingest(6010, kDay + 300);
	CHECK(acc.todayTips(kDay + 300) == 17);
	// The gateway's clock goes back: start over, nothing counted.
	acc.ingest(6020, kDay + 100);
	CHECK(acc.todayTips(kDay + 100) == 17 && !acc.hourValid(kDay + 100));
	acc.ingest(6021, kDay + 160);
	CHECK(acc.todayTips(kDay + 160) == 18);
	// The total wrapping past 2^32 is ordinary arithmetic.
	RainAccumulator w(0);
	w.ingest(0xFFFFFFFEu, kDay);
	w.ingest(0x00000003u, kDay + 60);
	CHECK(w.resets() == 1);                          // taken as going back: documented, 42 million inches away
}

int main() {
	testSteady();
	testMidnight();
	testLostAndGaps();
	testResets();
	std::printf("rain_accumulator_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
