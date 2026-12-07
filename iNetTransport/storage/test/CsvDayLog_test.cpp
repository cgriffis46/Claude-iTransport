// Host test for CsvDayLog and HttpLittleFsFiles as its iLogStore:
//  - the formatting (numbers against a long double reference, UTC, file
//    names with day offsets and before 1970's midnight);
//  - the log over a store in RAM that can refuse (Busy, NoSpace, Failed):
//    batching (records, age, requestFlush), the header once a file, the day
//    and undated/dated changes split into appends, hold-off and retry, drops
//    when full, uptime past 49 days of ms, and which old files go when space
//    is low (never the file being written, nor files that aren't the log's);
//  - the log on LittleFS on the simulated MX25R6435F: the CSV read back as
//    the web server reads it, an append waiting while the file is being read,
//    filling a small partition (old days removed, writing carries on), a full
//    file system leaving the file as it was, and a power cut at every program
//    and erase of an append (the file holds the old lines or all the new ones).
//
//   (L: a LittleFS v2.9 tree; cc -c -DLFS_NO_MALLOC -I$L $L/lfs.c $L/lfs_util.c)
//   (one line) g++ -std=c++14 -Wall -Wextra -DLFS_NO_MALLOC -Istorage/inc -Iinc -Ihttp/inc -Itest/sim -I$L
//       storage/test/CsvDayLog_test.cpp storage/src/CsvDayLog.cpp storage/src/QspiNorFlash.cpp
//       storage/src/LittleFsNor.cpp storage/src/HttpLittleFsFiles.cpp http/src/HttpDate.cpp
//       http/src/HttpFiles.cpp lfs.o lfs_util.o
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>
#include "CsvDayLog.h"
#include "HttpLittleFsFiles.h"
#include "LittleFsNor.h"
#include "QspiNorFlash.h"
#include "SimQspiNor.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }
static size_t countOf(const std::string& s, const std::string& part) {
    size_t n = 0;
    for (size_t p = s.find(part); p != std::string::npos; p = s.find(part, p + 1)) ++n;
    return n;
}

static const CsvDayLog::Column kCols[] = {{"t_c", 2}, {"rh_pct", 1}, {"p_hpa", 2}};
static const uint32_t kDay = 86400;
static const uint32_t k20261207 = 1796601600u;   // 2026-12-07T00:00:00Z

typedef CsvDayLogBuffers<16, 3, 1024> Log;

static CsvDayLog::Config config(uint16_t boot = 42) {
    CsvDayLog::Config c;
    c.columns = kCols;
    c.columnCount = 3;
    c.boot = boot;
    c.flushRecords = 4;
    c.flushMs = 60000;
    c.retryMs = 5000;
    c.minFreeBytes = 1000;
    c.spaceCheckMs = 3600000;
    return c;
}

// ---------------------------------------------------------------- formatting

static std::string num(float v, uint8_t d) {
    char b[24];
    const size_t n = CsvDayLog::formatNumber(v, d, b);
    return n == std::strlen(b) ? std::string(b) : std::string("<len>");
}

static void formatting() {
    std::printf("formatting\n");
    check(num(21.456f, 2) == "21.46" && num(-21.456f, 2) == "-21.46" && num(1013.25f, 2) == "1013.25" &&
              num(0, 0) == "0" && num(7, 3) == "7.000" && num(0.05f, 1) == "0.1" && num(2.5f, 0) == "3" &&
              num(-2.5f, 0) == "-3" && num(123456, 6) == "123456.000000",
          "numbers: rounded half away from zero, decimals kept");
    check(num(-0.004f, 2) == "0.00" && num(-0.0f, 1) == "0.0", "no \"-0\"");
    check(num(NAN, 2) == "" && num(INFINITY, 0) == "" && num(-INFINITY, 2) == "" && num(2e15f, 0) == "" &&
              num(1e14f, 2) == "" && num(1e13f, 2) == "9999999827968.00" && num(9.99e14f, 0) == "998999997808640" && num(1, 7) == "",
          "empty for NAN, infinities, 1e15 and over once scaled, and over 6 decimals");
    {
        std::mt19937 rng(7);
        bool ok = true;
        for (int i = 0; i < 100000 && ok; ++i) {
            const uint8_t d = static_cast<uint8_t>(rng() % 7);
            uint32_t bits = rng();
            float v;
            std::memcpy(&v, &bits, 4);
            if (i % 2) v = static_cast<float>(static_cast<int32_t>(rng()) / 1000.0);
            long double x = std::fabs(static_cast<long double>(v)) * std::pow(10.0L, d);
            char want[64] = "";
            if (std::isfinite(v) && x < 1e15L) {
                const unsigned long long n = static_cast<unsigned long long>(std::floor(x + 0.5L));
                const unsigned long long p = static_cast<unsigned long long>(std::pow(10.0L, d) + 0.5L);
                if (d) std::snprintf(want, sizeof want, "%s%llu.%0*llu", (v < 0 && n) ? "-" : "", n / p, (int)d, n % p);
                else std::snprintf(want, sizeof want, "%s%llu", (v < 0 && n) ? "-" : "", n);
            }
            if (num(v, d) != want) {
                std::printf("    %.9g with %u: \"%s\", want \"%s\"\n", (double)v, d, num(v, d).c_str(), want);
                ok = false;
            }
        }
        check(ok, "100000 random floats and decimals against a long double reference");
    }
    char u[21];
    CsvDayLog::formatUtc(0, u);
    const bool e = std::strcmp(u, "1970-01-01T00:00:00Z") == 0;
    CsvDayLog::formatUtc(k20261207 + 12 * 3600 + 34 * 60 + 56, u);
    check(e && std::strcmp(u, "2026-12-07T12:34:56Z") == 0, "UTC as ISO 8601");
    CsvDayLog::formatUtc(0xFFFFFFFFu, u);
    check(std::strcmp(u, "2106-02-07T06:28:15Z") == 0, "the last 32-bit second");

    char f[13];
    CsvDayLog::fileName(k20261207 + 100, 0, 42, f);
    std::string a = f;
    CsvDayLog::fileName(0, 0, 42, f);
    std::string b = f;
    CsvDayLog::fileName(0, 0, 65535, f);
    std::string c = f;
    check(a == "20261207.csv" && b == "b00042.csv" && c == "b65535.csv", "file names: the day, or the start");
    CsvDayLog::fileName(k20261207 + 4 * 3600, -6 * 3600, 1, f);   // 04:00 UTC is 22:00 the day before at -6 h
    a = f;
    CsvDayLog::fileName(k20261207 + 18 * 3600, 6 * 3600, 1, f);
    b = f;
    CsvDayLog::fileName(3600, -2 * 3600, 1, f);
    c = f;
    check(a == "20261206.csv" && b == "20261208.csv" && c == "19691231.csv", "a day offset moves the files' days");
}

// ---------------------------------------------------------------- a store in RAM

struct MemStore : iLogStore {
    std::map<std::string, std::string> files;
    std::vector<std::string> appendsTo;
    iLogStore::Result next = Result::Ok;   // the next append's answer, once
    int nextCount = 0;                     // ...for this many appends
    std::string busyFile;                  // being read: refused
    uint64_t total = 1 << 20, used = 0;    // used: set by the test
    int spaceCalls = 0, removes = 0;
    bool removeFails = false;

    Result appendLog(const char* path, const char* prefix, const uint8_t* data, size_t len) override {
        if (nextCount > 0) {
            --nextCount;
            return next;
        }
        if (busyFile == path) return Result::Busy;
        std::string& f = files[path];
        if (f.empty() && prefix) f += prefix;
        f.append(reinterpret_cast<const char*>(data), len);
        appendsTo.push_back(path);
        return Result::Ok;
    }
    bool listDir(const char* dir, FileFn fn, void* ctx) override {
        const std::string d = std::string(dir) + "/";
        for (const auto& kv : files)
            if (kv.first.compare(0, d.size(), d) == 0 && kv.first.find('/', d.size()) == std::string::npos)
                fn(kv.first.c_str() + d.size(), kv.second.size(), ctx);
        return true;
    }
    Result removeLog(const char* path) override {
        if (removeFails || busyFile == path) return Result::Busy;
        ++removes;
        used -= std::min<uint64_t>(used, files[path].size());
        files.erase(path);
        return Result::Ok;
    }
    bool space(uint64_t& t, uint64_t& f) override {
        ++spaceCalls;
        t = total;
        f = total - used;
        return true;
    }
};

static void addN(CsvDayLog& log, uint32_t& now, uint32_t& utc, int n, uint32_t stepMs = 1000) {
    for (int i = 0; i < n; ++i) {
        const float v[3] = {20.0f + i, 40.0f, 1013.25f};
        log.add(now, utc, v);
        log.poll(now);
        now += stepMs;
        if (utc) utc += stepMs / 1000;
    }
}

static void memLog() {
    std::printf("the log over a store in RAM\n");
    {
        CsvDayLog::Config bad = config();
        const CsvDayLog::Column cols[] = {{"t,c", 1}};
        bad.columns = cols, bad.columnCount = 1;
        MemStore s;
        Log a(s, bad);
        CsvDayLog::Config c2 = config();
        const CsvDayLog::Column cols2[] = {{"t", 7}};
        c2.columns = cols2, c2.columnCount = 1;
        Log b(s, c2);
        CsvDayLog::Config c3 = config();
        const CsvDayLog::Column four[] = {{"a", 1}, {"b", 1}, {"c", 1}, {"d", 1}};
        c3.columns = four, c3.columnCount = 4;
        Log c(s, c3);
        CsvDayLogBuffers<4, 3, 120> d(s, config());
        const float v[3] = {1, 2, 3};
        check(!a.begin(0) && !b.begin(0) && !c.begin(0) && !d.begin(0) && !a.add(0, 0, v),
              "refused: a comma in a name, 7 decimals, more columns than the buffers, a text buffer too small");
    }
    MemStore s;
    Log log(s, config());
    uint32_t now = 5000, utc = 0;
    check(log.begin(now), "begun");
    addN(log, now, utc, 3);
    check(s.files.empty() && log.waiting() == 3, "3 records wait (4 make an append)");
    addN(log, now, utc, 1);
    const std::string& b = s.files["/log/b00042.csv"];
    check(s.appendsTo.size() == 1 && log.waiting() == 0 &&
              b == "utc,boot,uptime_s,t_c,rh_pct,p_hpa\r\n,42,5,20.00,40.0,1013.25\r\n,42,6,21.00,40.0,1013.25\r\n"
                   ",42,7,22.00,40.0,1013.25\r\n,42,8,20.00,40.0,1013.25\r\n",
          "the 4th: one append to b00042.csv, the header first, no time, uptime in s");
    check(std::strcmp(log.lastFile(), "/log/b00042.csv") == 0, "lastFile()");

    utc = k20261207 + kDay - 2;   // the time is known: 23:59:58
    addN(log, now, utc, 4);
    check(s.appendsTo.size() == 3 && countOf(s.files["/log/20261207.csv"], "\r\n") == 3 &&
              countOf(s.files["/log/20261208.csv"], "\r\n") == 3,
          "4 records over midnight: one append to each day, each with its header");
    check(has(s.files["/log/20261207.csv"], "2026-12-07T23:59:59Z,42,10,21.00") &&
              has(s.files["/log/20261208.csv"], "2026-12-08T00:00:00Z,42,11,22.00"),
          "the times in the utc column, the uptime carrying on");
    addN(log, now, utc, 4);
    check(countOf(s.files["/log/20261208.csv"], "utc,boot") == 1 && countOf(s.files["/log/20261208.csv"], "\r\n") == 7,
          "the header only once a file");

    // Age and requestFlush.
    addN(log, now, utc, 1);   // added at now - 1000
    log.poll(now - 1000 + 59999);
    check(log.waiting() == 1, "one record 59.999 s old waits");
    log.poll(now - 1000 + 60000);
    check(log.waiting() == 0, "and goes at 60 s (flushMs)");
    addN(log, now, utc, 2);
    log.requestFlush();
    log.poll(now);
    check(log.waiting() == 0, "requestFlush(): written at the next poll");

    // Busy: retried after retryMs; full: refused and counted.
    const size_t appends = s.appendsTo.size();
    s.busyFile = "/log/20261208.csv";
    addN(log, now, utc, 4);
    check(log.waiting() == 4 && log.stats().busy == 1 && s.appendsTo.size() == appends,
          "the day's file being read: Busy, nothing written");
    log.poll(now - 1000 + 4999);   // refused at now - 1000
    check(log.stats().busy == 1, "not asked again within retryMs");
    addN(log, now, utc, 12);
    const float v[3] = {1, 2, 3};
    check(log.waiting() == 16 && !log.add(now, utc, v) && log.stats().dropped == 1,
          "16 waiting: the 17th refused and counted");
    s.busyFile.clear();
    now += 6000;
    log.poll(now);
    check(log.waiting() == 0 && log.stats().written == log.stats().added,
          "read no more: all 16 written at the next try, nothing lost but the refused one");

    // Failed: held off, then fine.
    s.next = iLogStore::Result::Failed;
    s.nextCount = 1;
    addN(log, now, utc, 4);
    check(log.waiting() == 4 && log.stats().failures == 1, "a failed append: the records wait");
    now += 5000;
    log.poll(now);
    check(log.waiting() == 0, "written after retryMs");

    // Uptime past 2^32 ms.
    {
        MemStore s2;
        Log l2(s2, config(7));
        uint32_t t = 0xFFFFF000u, u = 0;
        l2.begin(t);
        for (int i = 0; i < 4; ++i) {
            l2.add(t, u, v);
            t += 0x40000000u;   // 12.4 days a step
        }
        l2.poll(t);
        const std::string& f = s2.files["/log/b00007.csv"];
        check(has(f, ",7,4294963,") && has(f, ",7,5368705,") && has(f, ",7,6442446,") && has(f, ",7,7516188,"),
              "uptime_s keeps counting past 49.7 days of ms");
    }
}

static void retention() {
    std::printf("removing old files\n");
    MemStore s;
    CsvDayLog::Config c = config(10);
    c.minFreeBytes = 600;
    s.total = 11000;
    std::string blob(1000, 'x');
    for (const char* n : {"20261201.csv", "20261130.csv", "20261205.csv", "b00009.csv", "b00003.csv", "b65530.csv",
                          "b00010.csv", "notes.txt", "2026120.csv", "b0001x.csv"})
        s.files[std::string("/log/") + n] = blob;
    s.files["/other/20200101.csv"] = blob;
    s.used = 11 * 1000 - 200;   // 200 free
    Log log(s, c);
    uint32_t now = 0, utc = k20261207 + 3600;
    log.begin(now);
    log.poll(now);   // the first check
    check(log.stats().deleted == 1 && !s.files.count("/log/b65530.csv"),
          "the undated file of the start furthest back goes first (65530: 16 starts ago, wrapped)");
    check(s.spaceCalls == 1, "one space check");
    s.used = 11000 - 200;   // something else took the room again
    log.poll(now + 4999);
    check(s.spaceCalls == 1, "not measured again before retryMs");
    log.poll(now + 5000);
    check(log.stats().spaceChecks == 2 && log.stats().deleted == 2 && !s.files.count("/log/b00003.csv"),
          "measured again after retryMs: the next (start 3)");
    s.used = 11000 - 200;
    log.poll(now + 10000);
    s.used = 11000 - 200;
    log.poll(now + 15000);
    check(!s.files.count("/log/b00009.csv") && !s.files.count("/log/20261130.csv"),
          "then start 9, then the oldest day");
    log.poll(now + 20000);
    log.poll(now + 20000 + 3599999);
    check(log.stats().deleted == 4 && s.files.count("/log/20261201.csv") && s.files.count("/log/b00010.csv") &&
              s.files.count("/log/notes.txt") && s.files.count("/log/2026120.csv") && s.files.count("/log/b0001x.csv") &&
              s.files.count("/other/20200101.csv"),
          "enough free: nothing more; this start's undated file and anything not the log's kept");
    check(log.stats().spaceChecks == 5, "checks: at start, retryMs after each removal, then not for an hour");
    log.poll(now + 20000 + 3600000);
    check(log.stats().spaceChecks == 6, "and again after the hour");

    // Never the file being written; maxDeletes a check.
    MemStore s2;
    s2.total = 100000;
    for (int d = 1; d <= 20; ++d) {
        char n[32];
        std::snprintf(n, sizeof n, "/log/202611%02d.csv", d);
        s2.files[n] = blob;
    }
    s2.files["/log/20261207.csv"] = blob;
    s2.used = s2.total;   // full
    CsvDayLog::Config c2 = config(10);
    c2.minFreeBytes = 1000000;   // never enough
    Log l2(s2, c2);
    l2.begin(0);
    const float v[3] = {1, 2, 3};
    l2.add(0, utc, v);   // waiting for 20261207.csv
    l2.poll(0);
    check(l2.stats().deleted == 8 && s2.files.count("/log/20261109.csv") == 1 && !s2.files.count("/log/20261108.csv"),
          "8 at most a check, oldest first");
    for (uint32_t t = 5000; t < 100000; t += 5000) l2.poll(t);
    check(s2.files.size() == 1 && s2.files.count("/log/20261207.csv"), "never the file the waiting records go to");

    MemStore s3;
    s3.total = 5000;
    s3.files["/log/20261101.csv"] = blob;
    s3.used = 5000;
    s3.removeFails = true;
    Log l3(s3, c);
    l3.begin(0);
    l3.poll(0);
    check(l3.stats().deleteFailures == 1 && l3.stats().deleted == 0, "a file being read isn't removed: counted, tried later");

    // NoSpace from an append: a check at once.
    MemStore s4;
    s4.total = 100000;
    s4.files["/log/20261101.csv"] = blob;
    s4.used = 99999;
    CsvDayLog::Config c4 = config(10);
    c4.minFreeBytes = 500;
    c4.spaceCheckMs = 0xFFFFFFF0u;
    Log l4(s4, c4);
    l4.begin(0);
    s4.used = 1000;   // the first check finds room
    l4.poll(0);
    s4.used = 99999;
    s4.next = iLogStore::Result::NoSpace;
    s4.nextCount = 1;
    uint32_t t4 = 1000, u4 = utc;
    addN(l4, t4, u4, 4);
    check(l4.stats().full == 1 && l4.stats().deleted == 1 && !s4.files.count("/log/20261101.csv"),
          "an append finding the store full: old files removed at once");
    t4 += 5000;
    l4.poll(t4);
    check(l4.waiting() == 0 && s4.files.count("/log/20261207.csv"), "and the records written at the retry");
}

// ---------------------------------------------------------------- on LittleFS

static uint64_t g_us = 0;
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
static void yieldFn(void*) { g_us += 100; }

struct NoLock : iLock {
    int depth = 0, most = 0;
    void lock() override { most = std::max(most, ++depth); }
    void unlock() override { --depth; }
};

struct Rig {
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash;
    NoLock lock;
    LittleFsNor fs;
    HttpLittleFsFiles files;
    static QspiNorFlash::Config qc() {
        QspiNorFlash::Config c;
        c.yield = yieldFn;
        c.now = clockFn;
        return c;
    }
    static LittleFsNor::Config lc(iLock* l, uint32_t sectors) {
        LittleFsNor::Config c;
        c.lock = l;
        c.sectors = sectors;
        return c;
    }
    explicit Rig(uint32_t sectors = 0) : flash(bus, qc()), fs(flash, lc(&lock, sectors)), files(fs, "/www") {}
    bool start() { return flash.begin() && fs.mount(); }
    std::string read(const char* path) {
        size_t n = 0;
        void* f = files.open(path, n);
        if (f == nullptr) return "<none>";
        std::string s(n, '\0');
        size_t got = 0;
        while (got < n) {
            const size_t r = files.read(f, got, reinterpret_cast<uint8_t*>(&s[got]), n - got);
            if (r == 0) break;
            got += r;
        }
        files.close(f);
        return got == n ? s : "<short>";
    }
};

static void onLittleFs() {
    std::printf("on LittleFS on the simulated MX25R6435F\n");
    Rig r;
    check(r.start(), "mounted");
    CsvDayLog::Config c = config(3);
    Log log(r.files, c);
    uint32_t now = 1000, utc = k20261207 + 3600;
    log.begin(now);
    MemStore ref;   // the same records through a store in RAM
    Log refLog(ref, c);
    refLog.begin(now);
    uint32_t nowR = now, unixR = utc;
    addN(log, now, utc, 9);
    addN(refLog, nowR, unixR, 9);
    log.requestFlush();
    refLog.requestFlush();
    log.poll(now);
    refLog.poll(nowR);
    const std::string got = r.read("/log/20261207.csv");
    check(got == ref.files["/log/20261207.csv"] && countOf(got, "\r\n") == 10,
          "the day's CSV, read as the web server reads /log/20261207.csv: as written");
    check(r.lock.depth == 0 && r.lock.most == 1, "every call under the file system's lock, none nested");

    // Busy while being read.
    size_t n = 0;
    void* f = r.files.open("/log/20261207.csv", n);
    addN(log, now, utc, 4);
    check(f != nullptr && log.waiting() == 4 && log.stats().busy == 1, "an append while the file is being read: Busy");
    const iLogStore::Result rm = r.files.removeLog("/log/20261207.csv");
    r.files.close(f);
    check(rm == iLogStore::Result::Busy, "and removing it too");
    now += 5000;
    log.poll(now);
    check(log.waiting() == 0 && countOf(r.read("/log/20261207.csv"), "\r\n") == 14, "closed: written at the retry");
    struct Seen {
        std::string names;
    } seen;
    r.files.writeFile("/log/.hidden", reinterpret_cast<const uint8_t*>("x"), 1);
    r.files.writeFile("/log/sub/a.csv", reinterpret_cast<const uint8_t*>("x"), 1);
    check(r.files.listDir("/log", [](const char* name, size_t size, void* ctx) {
              static_cast<Seen*>(ctx)->names += std::string(name) + ":" + std::to_string(size) + " ";
          }, &seen) && seen.names == "20261207.csv:" + std::to_string(r.read("/log/20261207.csv").size()) + " ",
          "listDir(): the files in the folder with their sizes, not hidden ones or folders");
    Seen none;
    check(r.files.listDir("/nothing", [](const char*, size_t, void* ctx) { static_cast<Seen*>(ctx)->names = "x"; }, &none) &&
              none.names.empty(),
          "a folder that isn't there: no files");
}

// A small file system filled day after day.
static void filling() {
    std::printf("filling a 256 KB partition, a day at a time\n");
    Rig r(64);
    check(r.start() && r.fs.blockCount() == 64, "64 blocks");
    CsvDayLog::Config c = config(1);
    c.flushRecords = 16;
    c.minFreeBytes = 48 * 1024;
    c.spaceCheckMs = 3600000;
    CsvDayLogBuffers<16, 3, 2048> log(r.files, c);
    uint32_t now = 0, utc = k20261207;
    log.begin(now);
    std::vector<std::string> days;
    for (int d = 0; d < 40; ++d) {
        for (int i = 0; i < 1440 / 4; ++i) {   // every 4 minutes
            const float v[3] = {static_cast<float>(i % 300) / 10.0f, 50.5f, 1000.0f + d};
            log.add(now, utc, v);
            log.poll(now);
            now += 240000;
            utc += 240;
        }
    }
    log.requestFlush();
    log.poll(now);
    struct L {
        std::vector<std::string> names;
    } l;
    r.files.listDir("/log", [](const char* name, size_t, void* ctx) { static_cast<L*>(ctx)->names.push_back(name); }, &l);
    uint64_t total = 0, free = 0;
    r.files.space(total, free);
    std::sort(l.names.begin(), l.names.end());
    char what[200];
    std::snprintf(what, sizeof what,
                  "40 days of 360 records (%u written, %u failed): %u files left, %s..%s, %u removed, %llu KB free",
                  (unsigned)log.stats().written, (unsigned)log.stats().failures, (unsigned)l.names.size(),
                  l.names.empty() ? "" : l.names.front().c_str(), l.names.empty() ? "" : l.names.back().c_str(),
                  (unsigned)log.stats().deleted, (unsigned long long)(free / 1024));
    check(log.stats().written == 40 * 360 && log.stats().dropped == 0 && log.stats().deleted > 10 &&
              !l.names.empty() && l.names.back() == "20270115.csv",
          what);
    bool whole = true;
    for (const std::string& nm : l.names) {
        const std::string s = r.read(("/log/" + nm).c_str());
        if (countOf(s, "\r\n") != 361 || countOf(s, "utc,boot") != 1) whole = false;
    }
    check(whole, "every day left whole: its header and 360 records");
}

// A file system that has no room: the file stays as it was.
static void noRoom() {
    std::printf("a full file system\n");
    Rig r(8);
    check(r.start(), "8 blocks");
    std::string big(4000, 'z');
    int n = 0;
    while (n < 20 && r.files.writeFile(("/f" + std::to_string(n)).c_str(), reinterpret_cast<const uint8_t*>(big.data()),
                                       big.size()))
        ++n;
    check(n > 3 && r.files.remove("/f1") && r.files.remove("/f2") && r.files.remove("/f3"),
          "filled with 4 KB files, three removed");
    const std::string chunk(1500, 'q');
    iLogStore::Result res = iLogStore::Result::Ok;
    int appends = 0;
    std::string before;
    while (appends < 100) {
        before = r.read("/x.csv");
        res = r.files.appendLog("/x.csv", "h\r\n", reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size());
        if (res != iLogStore::Result::Ok) {
            if (res != iLogStore::Result::NoSpace) std::printf("    append %d: result %d\n", appends, (int)res);
            break;
        }
        ++appends;
    }
    check(res == iLogStore::Result::NoSpace && appends > 1, "appends until the store is full: NoSpace");
    check(r.read("/x.csv") == before, "the file as it was before the refused append");
    res = r.files.appendLog("/newdir/y.csv", "h\r\n", reinterpret_cast<const uint8_t*>("y\r\n"), 3);
    check(res == iLogStore::Result::NoSpace, "a new folder on the full store: NoSpace too (mkdir's error kept)");
    r.files.remove("/f0");
    check(r.files.appendLog("/x.csv", "h\r\n", reinterpret_cast<const uint8_t*>("ok\r\n"), 4) == iLogStore::Result::Ok &&
              r.read("/x.csv") == before + "ok\r\n",
          "room again: the next append lands after the old end");
}

// A power cut at each program and erase of an append: 100 records (about
// 4.4 KB, so the file's blocks change, not just its metadata) after 100.
typedef CsvDayLogBuffers<100, 3, 12288> BigLog;
static CsvDayLog::Config bigConfig() {
    CsvDayLog::Config c = config(5);
    c.flushRecords = 100;
    c.flushMs = 3600000;   // the 100 in one append
    return c;
}

static void powerCuts() {
    std::printf("power cuts\n");
    std::string first, second;
    {
        MemStore m;
        BigLog a(m, bigConfig());
        uint32_t t = 0, u = k20261207;
        a.begin(t);
        addN(a, t, u, 100);
        first = m.files["/log/20261207.csv"];
        addN(a, t, u, 100);
        second = m.files["/log/20261207.csv"];
    }
    int old = 0, fresh = 0, bad = 0, unmountable = 0;
    long k = 0;
    for (;; ++k) {
        Rig r(64);
        if (!r.start()) {
            ++bad;
            break;
        }
        BigLog a(r.files, bigConfig());
        uint32_t t = 0, u = k20261207;
        a.begin(t);
        addN(a, t, u, 100);
        if (r.read("/log/20261207.csv") != first) {
            ++bad;
            break;
        }
        r.chip.cutAfter = k;
        addN(a, t, u, 100);
        const bool cut = r.chip.dead;
        r.fs.unmount();
        r.chip.powerOn();
        g_us += 1000;
        const bool ok = r.flash.begin() && r.fs.mount();
        if (!ok) ++unmountable;
        const std::string got = ok ? r.read("/log/20261207.csv") : "<unmountable>";
        if (got == first) ++old;
        else if (got == second) ++fresh;
        else {
            if (bad == 0) std::printf("    cut after %ld: %zu bytes\n", k, got.size());
            ++bad;
        }
        if (!cut) break;
    }
    char what[200];
    std::snprintf(what, sizeof what, "a power cut at each of %ld points of a %zu byte append to %zu bytes: old lines "
                  "%d times, all new %d, never partial", k, second.size() - first.size(), first.size(), old, fresh);
    check(bad == 0 && unmountable == 0 && old > 0 && fresh > 0 && k > 10, what);
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    formatting();
    memLog();
    retention();
    onLittleFs();
    filling();
    noRoom();
    powerCuts();
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
