// Host test for xRainLogger: the reed switch's interrupt and the logger
// task on a single threaded FreeRTOS stand-in (test/stub, its stream
// buffer following FreeRTOS's rules), over the in-memory store. Steady
// rain with bounces, a burst, a tip's time to the log, no time at start
// (back-dated once known), a failing store, a stalled task, the waits.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Istub -I../inc -I../hw/freertos/inc -I../../../isensor/inc xrain_logger_test.cpp ../src/RainLog.cpp -o xrain_logger_test
#include <cstdio>
#include <map>
#include <vector>
#include "xRainLogger.h"
#include "RamRainStore.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace rain;
typedef xRainLogger<64> Logger;

static const uint64_t kUtc0 = 1792972800000ull + 15ull * 3600000u;   // 2026-10-26T15:00:00Z at tick 0... see anchor()

// The "interrupts": edges at given ticks.
static std::multimap<uint32_t, int> g_edges;
static Logger* g_logger = nullptr;
static int g_tipCallbacks = 0, g_loops = 0;
static uint32_t g_firstWritten = 0;        // the tick of the pass that first wrote a tip
static std::vector<std::pair<uint32_t, uint32_t>> g_writes;   // (tick, tips written so far) at each pass that wrote

static void fire(TickType_t t) {
	auto r = g_edges.equal_range(t);
	for (auto it = r.first; it != r.second; ++it) {
		BaseType_t woken = pdFALSE;
		g_logger->edgeFromISR(&woken);
	}
	g_edges.erase(r.first, r.second);
}

static void tipAt(uint32_t t, int bounces = 2) {
	g_edges.insert(std::make_pair(t, 0));
	for (int b = 1; b <= bounces; ++b) g_edges.insert(std::make_pair(t + 3 * b, 0));   // within the lockout
}

static void runUntil(Logger& l, uint32_t t) { while (stubrtos::tick() < t) l.step(); }

static uint32_t logged(RamRainStore& s, uint16_t y, uint8_t m) {
	RainLogReader r(s);
	const uint32_t n = r.open(y, m) ? r.count() : 0;
	r.close();
	return n;
}

static xRainLoggerConfig config() {
	xRainLoggerConfig c;
	c.onTipFromISR = [](void*, BaseType_t*) { ++g_tipCallbacks; };
	c.onLoop = [](void*) {
		++g_loops;
		const uint32_t w = g_logger->writer().stats().written;
		if (!g_firstWritten && w) g_firstWritten = stubrtos::tick();
		if (w && (g_writes.empty() || g_writes.back().second != w)) g_writes.push_back(std::make_pair((uint32_t)stubrtos::tick(), w));
	};
	return c;
}

static void reset() {
	stubrtos::tick() = 0;
	stubrtos::longestWait() = 0;
	stubrtos::waits() = 0;
	g_edges.clear();
	g_tipCallbacks = g_loops = 0;
	g_firstWritten = 0;
	g_writes.clear();
	stubrtos::onTick() = fire;
}

static void testSteady() {
	std::printf("steady rain\n");
	reset();
	RamRainStore s;
	CHECK(saveTotal(s, 5000));
	TimeBase tb;
	tb.set(kUtc0, 0);
	Logger l(s, tb, config());
	g_logger = &l;
	uint32_t seed = 0;
	CHECK(loadTotal(s, &seed) && seed == 5000);
	CHECK(l.begin(seed));
	CHECK(l.start("rain", 512, 1) && stubrtos::task().arg == &l);
	// 2"/hr for an hour: a tip every 18 s, each with two bounces.
	std::vector<uint32_t> times;
	for (uint32_t t = 10000; t <= 10000 + 3600000; t += 18000) { tipAt(t); times.push_back(t); }
	const int opensBefore = s.opens;
	runUntil(l, 10000 + 3600000 + 61000);
	CHECK(l.tips().total() == 5000 + times.size());
	CHECK(l.tips().bounces() == 2 * times.size());
	CHECK(g_tipCallbacks == (int)times.size());
	CHECK(logged(s, 2026, 10) == times.size());
	CHECK(l.waiting() == 0 && l.streamFull() == 0 && l.batchLost() == 0 && !l.storeFailing());
	// Every tip at its own time.
	RainLogReader r(s);
	CHECK(r.open(2026, 10));
	bool same = true;
	for (uint32_t i = 0; i < r.count(); ++i) {
		uint64_t u;
		if (!r.at(i, &u) || u != kUtc0 + times[i]) same = false;
	}
	CHECK(same);
	r.close();
	// Batched: a write a minute or so, not one a tip.
	const int writes = s.opens - opensBefore - 1;   // less the reader's
	// Tips 18 s apart: a batch is the four tips of a minute, written a
	// minute after its first; the next starts with the tip after: one write
	// every 72 s, about 50 in the hour.
	CHECK(writes >= 48 && writes <= 54);
	uint32_t tot = 0;
	CHECK(loadTotal(s, &tot) && tot == l.tips().total());
	CHECK(l.savedTotal() == tot);
	// Every wait has a timeout, never more than a minute.
	CHECK(stubrtos::longestWait() <= 60000);
	CHECK(g_loops > 0);
}

static void testLatencyAndBurst() {
	std::printf("one tip's time to the log, and a burst\n");
	reset();
	RamRainStore s;
	TimeBase tb;
	tb.set(kUtc0, 0);
	Logger l(s, tb, config());
	g_logger = &l;
	l.begin(0);
	// Time only moves inside the task's waits, so every edge is set up
	// before running, and the passes that wrote are recorded (onLoop).
	tipAt(5000);
	for (uint32_t t = 100000; t < 110000; t += 100) tipAt(t, 0);     // 10 tips a second (the lockout's limit) for 10 s
	for (uint32_t t = 200000; t < 201000; t += 50) g_edges.insert(std::make_pair(t, 0));   // faster than the lockout
	g_writes.clear();
	runUntil(l, 300000);
	CHECK(g_firstWritten == 5000 + 60000);   // in the log a minute after it fell, not before
	// The burst: woken by the trigger level at every 32nd tip, so written
	// as each 32 arrive; the last 4 a minute after the first of them.
	const std::vector<std::pair<uint32_t, uint32_t>> want = {
		{65000, 1}, {103100, 33}, {106300, 65}, {109500, 97}, {169600, 101}, {260000, 111}};
	CHECK(g_writes == want);
	CHECK(l.streamFull() == 0);
	CHECK(l.tips().total() == 111 && l.tips().bounces() == 2 + 10);   // the first tip's two, and every other fast edge
	CHECK(logged(s, 2026, 10) == 111);
}

static void testNoTime() {
	std::printf("no time at start\n");
	reset();
	RamRainStore s;
	TimeBase tb;                            // the RTC lost its time; waiting for a sync
	Logger l(s, tb, config());
	g_logger = &l;
	l.begin(0);
	for (uint32_t t = 1000; t <= 40000; t += 3000) tipAt(t);
	runUntil(l, 300000);
	CHECK(logged(s, 2026, 10) == 0);
	CHECK(l.waiting() == 14 && l.tips().total() == 14);
	uint32_t tot = 0;
	CHECK(loadTotal(s, &tot) && tot == 14);   // the total is kept even so
	CHECK(stubrtos::longestWait() <= 60000);
	// The gateway's time sync arrives: tick 300000 is 15:05:00Z.
	tb.set(kUtc0 + 300000, 300000);
	runUntil(l, 306000);
	CHECK(logged(s, 2026, 10) == 14);
	RainLogReader r(s);
	uint64_t u = 0;
	CHECK(r.open(2026, 10) && r.at(0, &u) && u == kUtc0 + 1000);   // dated back to when it fell
	r.close();
}

static void testStoreFailing() {
	std::printf("store failing\n");
	reset();
	RamRainStore s;
	TimeBase tb;
	tb.set(kUtc0, 0);
	Logger l(s, tb, config());
	g_logger = &l;
	l.begin(0);
	s.failAllAppends = true;
	for (uint32_t t = 1000; t < 1000 + 80 * 1000; t += 1000) tipAt(t, 0);   // 80 tips
	runUntil(l, 120000);
	CHECK(l.storeFailing());
	CHECK(l.waiting() == 64);                          // the batch full, the rest held in the stream buffer
	CHECK(l.batchLost() == 0 && l.streamFull() == 0);
	CHECK(stubrtos::longestWait() <= 60000);
	// Another 70: the stream buffer fills too (64 stamps); the log loses
	// the rest, the total doesn't.
	for (uint32_t t = 130000; t < 130000 + 70 * 1000; t += 1000) tipAt(t, 0);
	runUntil(l, 230000);
	CHECK(l.waiting() == 64 && l.streamFull() == 22);
	CHECK(l.tips().total() == 150);
	CHECK(logged(s, 2026, 10) == 0);
	s.failAllAppends = false;
	runUntil(l, 240000);
	CHECK(!l.storeFailing());
	CHECK(logged(s, 2026, 10) >= 64);
	runUntil(l, 400000);
	CHECK(logged(s, 2026, 10) == 128 && l.waiting() == 0);
}

static void testStalled() {
	std::printf("stalled task\n");
	reset();
	RamRainStore s;
	TimeBase tb;
	tb.set(kUtc0, 0);
	Logger l(s, tb, config());
	g_logger = &l;
	l.begin(0);
	// 70 tips with the task not running: 64 fit the stream buffer.
	for (int i = 0; i < 70; ++i) {
		stubrtos::tick() += 200;
		BaseType_t w = pdFALSE;
		l.edgeFromISR(&w);
	}
	CHECK(l.streamFull() == 6 && l.tips().total() == 70);
	runUntil(l, stubrtos::tick() + 1000);
	CHECK(logged(s, 2026, 10) == 64);
}

int main() {
	testSteady();
	testLatencyAndBurst();
	testNoTime();
	testStoreFailing();
	testStalled();
	std::printf("xrain_logger_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
