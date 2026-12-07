// Host test for the rain log: its month arithmetic and header, the writer
// and reader on an in-memory store (RamRainStore, with faults), and, built
// with RAIN_HAVE_LITTLEFS, the same on LittleFS on a simulated SPI NOR
// chip (iNetTransport's SimSpiNor) with the power cut at every flash
// operation of an append.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I../inc -I../../../isensor/inc rain_log_test.cpp ../src/RainLog.cpp -o rain_log_test
// (with LittleFS: add -DRAIN_HAVE_LITTLEFS -DLFS_NO_MALLOC -I../storage/inc, iNetTransport's storage/inc,
//  inc, test/sim and itransport's inc, ../storage/src/LittleFsRainStore.cpp, SpiNorFlash.cpp, LittleFsNor.cpp,
//  and LittleFS's lfs.c and lfs_util.c compiled as C)
#include <cstdio>
#include <cstring>
#include <vector>
#include "RainLog.h"
#include "RamRainStore.h"
#ifdef RAIN_HAVE_LITTLEFS
#include <mutex>
#include "LittleFsRainStore.h"
#include "SpiNorFlash.h"
#include "SimSpiNor.h"
#endif

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace rain;

static const uint64_t kOct1 = 1790812800ull * 1000u;   // 2026-10-01T00:00:00Z
static const uint64_t kNov1 = 1793491200ull * 1000u;
static const uint64_t kOct26 = 1792972800ull * 1000u;

static void testMonths() {
	uint16_t y; uint8_t m; uint32_t s;
	CHECK(monthOf(kOct26 + 12345, &y, &m, &s) && y == 2026 && m == 10 && s == 1790812800u);
	CHECK(monthOf(kOct1, &y, &m, &s) && m == 10 && s == 1790812800u);
	CHECK(monthOf(kNov1 - 1, &y, &m, &s) && m == 10);
	CHECK(monthOf(kNov1, &y, &m, &s) && m == 11 && s == 1793491200u);
	CHECK(monthOf(1835481600ull * 1000u - 1, &y, &m, &s) && y == 2028 && m == 2 && s == 1832976000u);  // leap February
	CHECK(monthOf(946684800ull * 1000u, &y, &m, &s) && y == 2000 && m == 1 && s == 946684800u);
	CHECK(monthOf(4099766400ull * 1000u + 31ull * 86400000u - 1, &y, &m, &s) && y == 2099 && m == 12);
	CHECK(!monthOf(946684800ull * 1000u - 1, &y, &m, &s));                 // 1999
	CHECK(!monthOf(4099766400ull * 1000u + 31ull * 86400000u, &y, &m, &s)); // 2100
	CHECK(!monthOf(0xFFFFFFFFFFFFull, &y, &m, &s));
	// A 31 day month's last ms still fits a record.
	CHECK(kNov1 - 1 - kOct1 < 0xFFFFFFFFull);

	char p[kLogPathCap];
	monthPath(2026, 3, p, sizeof p);
	CHECK(std::strcmp(p, "rain/2026-03.bin") == 0);

	LogHeader h = {kLogVersion, kTipMicrometres, 2026, 10, 0, 1790812800u};
	uint8_t b[kLogHeaderBytes];
	encodeHeader(h, b);
	const uint8_t want[kLogHeaderBytes] = {'R', 'A', 'I', 'N', 1, 16, 0xFE, 0x00, 0xEA, 0x07, 10, 0, 0x80, 0xA2, 0xBD, 0x6A};
	CHECK(std::memcmp(b, want, sizeof want) == 0);
	LogHeader d;
	CHECK(decodeHeader(b, &d) && d.year == 2026 && d.month == 10 && d.tipUm == 254 && d.startUnix == 1790812800u);
	b[12] ^= 1;
	CHECK(!decodeHeader(b, &d));          // the start doesn't match the month
	b[12] ^= 1; b[4] = 2;
	CHECK(!decodeHeader(b, &d));          // another version
	b[4] = 1; b[0] = 'X';
	CHECK(!decodeHeader(b, &d));
}

// Everything a store must do for the log; s starts empty.
static void suite(iRainStore& s, const char* name) {
	std::printf("%s\n", name);
	RainLogWriter w(s);
	RainLogReader r(s);
	CHECK(!r.open(2026, 10));             // nothing yet

	// A 12" day: 1200 tips, written in batches of 32 as the logger does.
	std::vector<uint64_t> day;
	for (int i = 0; i < 1200; ++i) day.push_back(kOct26 + (uint64_t)i * 72000u);   // every 72 s
	size_t at = 0;
	while (at < day.size()) {
		const size_t n = day.size() - at < 32 ? day.size() - at : 32;
		CHECK(w.write(&day[at], n) == n);
		at += n;
	}
	CHECK(w.stats().written == 1200 && w.stats().files == 1 && w.stats().errors == 0);
	CHECK(r.open(2026, 10));
	CHECK(r.count() == 1200);
	CHECK(r.header().startUnix == 1790812800u && r.header().tipUm == 254);
	uint64_t t = 0;
	CHECK(r.at(0, &t) && t == kOct26);
	CHECK(r.at(1199, &t) && t == kOct26 + 1199ull * 72000u);
	CHECK(!r.at(1200, &t));
	uint32_t idx = 0, n = 0;
	CHECK(r.lowerBound(kOct26 + 3600000u, &idx) && idx == 50);              // the first tip of the second hour
	CHECK(r.lowerBound(kOct26 + 3600001u, &idx) && idx == 51);
	CHECK(r.lowerBound(kOct1, &idx) && idx == 0);
	CHECK(r.lowerBound(kNov1 + 5, &idx) && idx == 1200);
	CHECK(r.countBetween(kOct26 + 3600000u, kOct26 + 7200000u, &n) && n == 50);   // 0.50" that hour
	CHECK(r.countBetween(kOct26, kOct26 + 86400000u, &n) && n == 1200);
	CHECK(!r.countBetween(kOct26 + 5, kOct26, &n));
	r.close();

	// Across the month's end in one batch: two files.
	const uint64_t edge[3] = {kNov1 - 100, kNov1 + 100, kNov1 + 200};
	CHECK(w.write(edge, 3) == 3);
	CHECK(w.stats().files == 2);
	CHECK(r.open(2026, 10) && r.count() == 1201 && r.at(1200, &t) && t == kNov1 - 100);
	CHECK(r.open(2026, 11) && r.count() == 2 && r.at(0, &t) && t == kNov1 + 100);
	r.close();

	// The clock set back: written as the last time, the order kept.
	const uint64_t back[2] = {kNov1 + 50, kNov1 + 300};
	CHECK(w.write(back, 2) == 2);
	CHECK(w.stats().clamped == 1);
	CHECK(r.open(2026, 11) && r.count() == 4 && r.at(2, &t) && t == kNov1 + 200 && r.at(3, &t) && t == kNov1 + 300);
	r.close();

	// Outside 2000..2099: dropped, the rest written.
	const uint64_t odd[3] = {1000, kNov1 + 400, 4200000000000ull};
	CHECK(w.write(odd, 3) == 3);
	CHECK(w.stats().dropped == 2);
	CHECK(r.open(2026, 11) && r.count() == 5);
	r.close();

	// The total.
	uint32_t tot = 0;
	CHECK(!loadTotal(s, &tot));
	CHECK(saveTotal(s, 123456) && loadTotal(s, &tot) && tot == 123456);
	CHECK(saveTotal(s, 123457) && loadTotal(s, &tot) && tot == 123457);
}

static void testRamFaults() {
	RamRainStore s;
	suite(s, "RAM store");
	CHECK(s.maxOpen == 1 && !s.isOpen());   // one file at a time, closed between batches

	RainLogWriter w(s);
	RainLogReader r(s);
	const uint64_t a[4] = {kOct26 + 90000000u, kOct26 + 90001000u, kOct26 + 90002000u, kOct26 + 90003000u};
	// An append fails: nothing dealt with, nothing written; the retry writes once.
	s.failAppendIn = 0;
	CHECK(w.write(a, 4) == 0 && w.stats().errors == 1);
	CHECK(r.open(2026, 10) && r.count() == 1201);
	r.close();
	CHECK(w.write(a, 4) == 4);
	CHECK(r.open(2026, 10) && r.count() == 1205);
	r.close();
	// A sync fails: the same.
	const uint64_t b[2] = {kOct26 + 90004000u, kOct26 + 90005000u};
	s.failSyncIn = 0;
	CHECK(w.write(b, 2) == 0);
	CHECK(w.write(b, 2) == 2);
	CHECK(r.open(2026, 10) && r.count() == 1207);
	r.close();
	// Open fails.
	s.failOpenIn = 0;
	CHECK(w.write(b, 2) == 0 && w.stats().errors == 3);
	// The second month's run fails after the first was written: the first
	// is dealt with, the rest are left.
	const uint64_t c[3] = {kNov1 - 10, kNov1 + 500, kNov1 + 600};
	s.failAppendIn = 1;
	CHECK(w.write(c, 3) == 1);
	CHECK(w.write(c + 1, 2) == 2);

	// A file that isn't ours is never written to.
	RamRainStore f;
	f.files["rain/2026-10.bin"] = std::vector<uint8_t>(16, 0x55);
	RainLogWriter fw(f);
	CHECK(fw.write(a, 1) == 0 && fw.stats().badFile == 1);
	CHECK(f.files["rain/2026-10.bin"] == std::vector<uint8_t>(16, 0x55));
	RainLogReader fr(f);
	CHECK(!fr.open(2026, 10));
	// Nor one with a part record, or another month's header.
	RamRainStore g;
	RainLogWriter gw(g);
	CHECK(gw.write(a, 1) == 1);
	std::vector<uint8_t> good = g.files["rain/2026-10.bin"];
	g.files["rain/2026-10.bin"].push_back(0);
	CHECK(gw.write(a + 1, 1) == 0 && gw.stats().badFile == 1);
	g.files["rain/2026-11.bin"] = good;   // October's header under November's name
	CHECK(gw.write(c + 1, 1) == 0 && gw.stats().badFile == 2);
	// A corrupt total isn't believed.
	RamRainStore h;
	CHECK(saveTotal(h, 77));
	h.files["rain/total"][5] ^= 1;
	uint32_t tot = 0;
	CHECK(!loadTotal(h, &tot));
	h.files["rain/total"].resize(8);
	CHECK(!loadTotal(h, &tot));
}

#ifdef RAIN_HAVE_LITTLEFS
static uint32_t g_ms = 0;
static uint32_t clockFn(void*) { return g_ms; }
static void yieldFn(void*) { ++g_ms; }
struct StdLock : iLock {
	std::recursive_mutex m;
	void lock() override { m.lock(); }
	void unlock() override { m.unlock(); }
};

static void testLittleFs() {
	SimSpiNor chip(0xEF4015, 2u << 20);       // W25Q16: 2 MB
	FakeNorBus bus(chip);
	SpiNorFlash::Config fc;
	fc.yield = yieldFn;
	fc.now = clockFn;
	SpiNorFlash flash(bus, fc);
	CHECK(flash.begin());
	StdLock lock;
	LittleFsNor::Config lc;
	lc.lock = &lock;
	{
		LittleFsNor fs(flash, lc);
		CHECK(fs.mount());
		LittleFsRainStore s(fs);
		suite(s, "LittleFS on SPI NOR");
		std::printf("  (%u erases, %u programs)\n", fs.erases(), fs.programs());
		fs.unmount();
	}
	{
		// Mounted again: all there.
		LittleFsNor fs(flash, lc);
		CHECK(fs.mount());
		LittleFsRainStore s(fs);
		RainLogReader r(s);
		CHECK(r.open(2026, 10) && r.count() == 1201);
		CHECK(r.open(2026, 11) && r.count() == 5);
		r.close();
		uint32_t tot = 0;
		CHECK(loadTotal(s, &tot) && tot == 123457);
		CHECK(!s.open("rain/none.bin", false));
		CHECK(chip.misuse == 0);
	}

	std::printf("power cuts\n");
	// A batch of 32 appended to October with the power failing after k
	// flash operations, for every k until one completes: afterwards the
	// month holds either none of the batch or all of it, readable.
	std::vector<uint64_t> batch;
	for (int i = 0; i < 32; ++i) batch.push_back(kNov1 - 99 + (uint64_t)i);   // after October's last tip, so none is clamped
	int none = 0, all = 0, bad = 0;
	long k = 0;
	uint32_t before = 0;
	for (;; ++k) {
		{
			LittleFsNor fs(flash, lc);
			fs.mount();
			LittleFsRainStore s(fs);
			RainLogReader r(s);
			before = r.open(2026, 10) ? r.count() : 0;
			r.close();
			RainLogWriter w(s);
			chip.cutAfter = k;
			w.write(batch.data(), batch.size());
			s.close();
		}
		const bool completed = !chip.dead;
		chip.powerOn();
		flash.begin();
		LittleFsNor fs(flash, lc);
		LittleFsRainStore s(fs);
		RainLogReader r(s);
		uint32_t cnt = 0;
		uint64_t last = 0;
		if (!fs.mount() || !r.open(2026, 10)) ++bad;
		else {
			cnt = r.count();
			r.at(cnt - 1, &last);
			if (cnt == before) ++none;
			else if (cnt == before + 32 && last == batch.back()) ++all;
			else ++bad;
		}
		r.close();
		if (completed) break;
		// Put October back as it was before this try, so each k starts alike.
		if (cnt != before) { CHECK(false); break; }
	}
	std::printf("  cut at each of %ld points: none of the batch %d times, all %d, broken %d\n", k, none, all, bad);
	CHECK(bad == 0 && none > 0 && all == 1);
}
#endif

int main() {
	testMonths();
	testRamFaults();
#ifdef RAIN_HAVE_LITTLEFS
	testLittleFs();
#endif
	std::printf("rain_log_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
