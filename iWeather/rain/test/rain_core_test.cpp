// Host test for the rain node's pure logic: the tip counter's debounce,
// rain rate, the time base, the report scheduler, the log batcher and the
// messages' byte layout.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I../inc rain_core_test.cpp ../src/RainMessages.cpp -o rain_core_test
#include <cstdio>
#include <cstring>
#include "RainTipCounter.h"
#include "RainRate.h"
#include "RainTimeBase.h"
#include "RainReportScheduler.h"
#include "RainLogBatcher.h"
#include "RainMessages.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace rain;

static void testCounter() {
	TipCounter c(100);
	c.seed(1000);
	CHECK(c.total() == 1000);
	CHECK(c.lastIntervalMs() == TipCounter::kNoInterval);
	// A tip and its bounces (closing and opening), within the lockout.
	CHECK(c.onEdge(5000));
	CHECK(!c.onEdge(5002));
	CHECK(!c.onEdge(5009));
	CHECK(!c.onEdge(5099));
	CHECK(c.total() == 1001);
	CHECK(c.bounces() == 3);
	CHECK(c.lastIntervalMs() == TipCounter::kNoInterval);   // one tip: no interval yet
	// Exactly the lockout later is a tip.
	CHECK(c.onEdge(5100));
	CHECK(c.lastIntervalMs() == 100);
	CHECK(c.onEdge(41100));
	CHECK(c.lastIntervalMs() == 36000);
	CHECK(c.lastTipMs() == 41100);
	CHECK(c.total() == 1003);
	CHECK(c.minIntervalTake() == 100);
	CHECK(c.minIntervalTake() == TipCounter::kNoInterval);   // restarted
	// Across the ms count's wrap.
	TipCounter w(100);
	CHECK(w.onEdge(0xFFFFFFF0u));
	CHECK(!w.onEdge(0x00000010u));        // 32 ms later
	CHECK(w.onEdge(0x00000060u));         // 112 ms later
	CHECK(w.lastIntervalMs() == 112);
	CHECK(w.total() == 2);
	// The very first edge at time 0 counts.
	TipCounter z(100);
	CHECK(z.onEdge(0));
	CHECK(z.total() == 1);
}

static void testRate() {
	CHECK(rateFromInterval(36000) == 100);        // a tip every 36 s: 1.00 in/hr
	CHECK(rateFromInterval(3600000 / 250) == 250);
	CHECK(rateFromInterval(TipCounter::kNoInterval) == 0);
	CHECK(rateFromInterval(0) == 0);
	CHECK(rateFromInterval(15 * 60 * 1000) == 4);  // the slowest still counted
	CHECK(rateFromInterval(15 * 60 * 1000 + 1) == 0);
	CHECK(rateFromInterval(10) == 65535);         // clamped
	// Decay: once the time since the last tip is longer than the interval.
	CHECK(rateNow(36000, 1000) == 100);
	CHECK(rateNow(36000, 36000) == 100);
	CHECK(rateNow(36000, 72000) == 50);
	CHECK(rateNow(36000, 15 * 60 * 1000 + 1) == 0);
	CHECK(rateNow(TipCounter::kNoInterval, 10) == 0);   // a single tip
	TipCounter c(100);
	c.onEdge(1000);
	CHECK(rateNow(c, 2000) == 0);
	c.onEdge(19000);                               // 18 s: 2.00 in/hr
	CHECK(rateNow(c, 20000) == 200);
	CHECK(rateNow(c, 19000 + 36000) == 100);
	CHECK(rateNow(c, 18999) == 200);               // the tip landed after "now" was read
}

static void testTimeBase() {
	TimeBase tb;
	uint64_t u = 0;
	CHECK(!tb.valid());
	CHECK(!tb.toUtc(5, &u));
	const uint64_t t0 = 1793000000000ull;          // 2026-10-26, ms
	tb.set(t0, 10000);
	CHECK(tb.valid());
	CHECK(tb.toUtc(10000, &u) && u == t0);
	CHECK(tb.toUtc(12345, &u) && u == t0 + 2345);
	CHECK(tb.toUtc(9000, &u) && u == t0 - 1000);    // before the anchor
	// Across the wrap: anchor just before it, stamp after.
	tb.set(t0, 0xFFFFFF00u);
	CHECK(tb.toUtc(0x00000100u, &u) && u == t0 + 0x200);
	// Not before 1970.
	tb.set(500, 1000);
	CHECK(!tb.toUtc(0, &u));
	CHECK(tb.toUtc(600, &u) && u == 100);
	tb.invalidate();
	CHECK(!tb.valid());
}

static void testScheduler() {
	ReportScheduler s(60000, 900000, 900000);
	CHECK(s.due(0, 10));                       // at start
	s.sent(0, 10);
	CHECK(!s.due(1000, 10));
	CHECK(s.waitMs(1000) == 899000);           // dry: 15 min
	CHECK(s.due(900000, 10));
	s.sent(900000, 10);
	// The first tip of a storm: at once.
	CHECK(s.due(950000, 11));
	s.sent(950000, 11);
	CHECK(s.raining(950000));
	CHECK(!s.due(951000, 12));                 // raining now: every minute, not every tip
	CHECK(s.waitMs(951000) == 59000);
	CHECK(s.due(1010000, 12));
	s.sent(1010000, 12);
	// Rain stops: still every minute until 15 min after the last tip
	// (seen at 951000), then the heartbeat again.
	CHECK(s.due(1070000, 12));
	s.sent(1070000, 12);
	CHECK(s.raining(1850000));
	CHECK(!s.raining(951000 + 900000));
	s.sent(1851000, 12);
	CHECK(!s.due(1911000, 12));                // dry: no minute report
	CHECK(s.waitMs(1911000) == 840000);
	// A report not queued stays due.
	CHECK(s.due(1851000 + 900000, 12));
	CHECK(s.due(1851000 + 900001, 12));
	// The ms count wraps (49.7 days) without a false "raining".
	ReportScheduler w(60000, 900000, 900000);
	w.due(0, 1); w.sent(0, 1);
	w.due(100, 2); w.sent(100, 2);
	for (uint64_t t = 900000; t < 0x100000000ull + 1800000; t += 900000) {
		if (w.due((uint32_t)t, 2)) w.sent((uint32_t)t, 2);
	}
	CHECK(!w.raining(0x00000100u));
}

static void testBatcher() {
	LogBatcher<8> b(4, 60000, 60000, 5000);
	CHECK(!b.due(0));
	CHECK(b.waitMs(0) == 60000);               // idle
	b.add(1000);
	CHECK(!b.due(1000));
	CHECK(b.waitMs(1000) == 60000);
	CHECK(b.waitMs(31000) == 30000);
	CHECK(b.due(61000));                       // the oldest is 60 s old
	b.add(2000); b.add(3000);
	b.add(4000);
	CHECK(b.due(4000));                        // four waiting
	CHECK(b.waitMs(4000) == 0);
	b.take(3);
	CHECK(b.count() == 1 && b.stamp(0) == 4000);
	CHECK(!b.due(5000));
	// Failure holds off retryMs, even when due.
	b.failed(70000);
	CHECK(!b.due(70000));
	CHECK(b.waitMs(70000) == 5000);
	CHECK(b.due(75000));
	b.take(1);
	CHECK(b.count() == 0);
	CHECK(!b.due(80000));                      // take() ends the hold
	// Full: refused and counted.
	for (int i = 0; i < 10; ++i) b.add(100000 + i);
	CHECK(b.count() == 8 && b.lost() == 2);
	CHECK(b.stamp(7) == 100007);
	b.take(100);
	CHECK(b.count() == 0);
	// Across the wrap.
	b.add(0xFFFFFF00u);
	CHECK(!b.due(0x00000100u));
	CHECK(b.waitMs(0x00000100u) == 60000 - 0x200);
	CHECK(b.due(0xFFFFFF00u + 60000u));
}

static void testMessages() {
	Report r = {report_time_valid | report_log_lost, 0x1234, 0xA1B2C3D4u, 1793000000u, 250, 4000, 3300, 7};
	uint8_t b[kReportBytes];
	encodeReport(r, b);
	const uint8_t want[kReportBytes] = {1, 0x05, 0x34, 0x12, 0xD4, 0xC3, 0xB2, 0xA1,
		0x40, 0x02, 0xDF, 0x6A, 0xFA, 0x00, 0xA0, 0x0F, 0xE4, 0x0C, 0x07, 0x00};
	CHECK(std::memcmp(b, want, sizeof want) == 0);
	Report d;
	CHECK(decodeReport(b, sizeof b, &d));
	CHECK(d.flags == r.flags && d.seq == r.seq && d.total == r.total && d.unixTime == r.unixTime);
	CHECK(d.rate == 250 && d.peakRate == 4000 && d.batteryMv == 3300 && d.bounces == 7);
	CHECK(!decodeReport(b, kReportBytes - 1, &d));
	b[0] = 2;
	CHECK(!decodeReport(b, sizeof b, &d));

	uint8_t t[kTimeSyncBytes];
	encodeTimeSync(0x0000019Aabcdef12ull, t);
	const uint8_t wantT[kTimeSyncBytes] = {1, 0, 0x12, 0xEF, 0xCD, 0xAB, 0x9A, 0x01, 0, 0};
	CHECK(std::memcmp(t, wantT, sizeof wantT) == 0);
	uint64_t u = 0;
	CHECK(decodeTimeSync(t, sizeof t, &u) && u == 0x0000019Aabcdef12ull);
	CHECK(!decodeTimeSync(t, 9, &u));

	CHECK(timeSyncSteps(false, 0, 5));
	CHECK(!timeSyncSteps(true, 10000, 12000));
	CHECK(timeSyncSteps(true, 10000, 12001));
	CHECK(timeSyncSteps(true, 12001, 10000));
	CHECK(!timeSyncSteps(true, 12000, 10000));
}

int main() {
	testCounter();
	testRate();
	testTimeBase();
	testScheduler();
	testBatcher();
	testMessages();
	std::printf("rain_core_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
