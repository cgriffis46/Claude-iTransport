// upy_lfs_test: upy::LittleFsProgramStore on LittleFS (iNetTransport's
// LittleFsNor) on the simulated MX25R6435F (SimQspiChip): list, upload,
// replace, remove, the Busy rules, a full file system, maxBytes, a power cut
// at every flash operation of an upload that replaces a program (the old
// one or the new one after, never a mix, no .part listed), and a program
// run from the flash by xMpThread.
//
//   cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON -DLITTLEFS_DIR=<littlefs v2.9>
//   cmake --build build && ./build/upy_lfs_test
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "LittleFsProgramStore.h"
#include "ProgramConsole.h"
#include "QspiNorFlash.h"
#include "SimQspiNor.h"
#include "cmsis_os2.h"
#include "programs_mpy.h"
#include "xMpThread.h"

using PR = idisplay::iPrograms::Result;

extern "C" const char* __tsan_default_suppressions() { return "race:mp_sched_vm_abort\n"; }
extern "C" const char* __asan_default_options() { return "detect_stack_use_after_return=0"; }

static int g_checks = 0, g_failed = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

namespace {

uint64_t g_us = 0;
uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
void yieldFn(void*) { g_us += 100; }

struct StdLock : iLock {
    std::mutex m;
    int depth = 0;
    void lock() override { m.lock(); ++depth; }
    void unlock() override { --depth; m.unlock(); }
};

struct Rig {
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash;
    StdLock lock;
    LittleFsNor fs;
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
    explicit Rig(uint32_t sectors = 32) : flash(bus, qc()), fs(flash, lc(&lock, sectors)) {}
    bool start() { return flash.begin() && fs.mount(); }
    bool restart() {
        fs.unmount();
        chip.powerOn();
        g_us += 1000;
        return start();
    }
    bool exists(const char* path) {
        struct lfs_info i;
        iLockGuard g(&lock);
        return lfs_stat(fs.lfs(), path, &i) == 0;
    }
};

std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 5));
    return v;
}

PR put(upy::iProgramStore& s, const char* name, const std::vector<uint8_t>& d, size_t piece = 48) {
    PR r = s.beginWrite(name, (uint32_t)d.size());
    if (r != PR::Ok) return r;
    for (size_t at = 0; at < d.size(); at += piece) {
        r = s.write(d.data() + at, std::min(piece, d.size() - at));
        if (r != PR::Ok) return r;
    }
    return s.commit();
}

std::vector<uint8_t> get(upy::iProgramStore& s, const char* name, PR* res = nullptr) {
    uint32_t n = 0;
    std::vector<uint8_t> d;
    const PR r = s.openRead(name, n);
    if (res) *res = r;
    if (r != PR::Ok) return d;
    uint8_t buf[100];
    for (;;) {
        const int k = s.read(buf, sizeof buf);
        if (k <= 0) break;
        d.insert(d.end(), buf, buf + k);
    }
    s.closeRead();
    if (d.size() != n) d.clear();
    return d;
}

std::vector<std::string> names(upy::iProgramStore& s) {
    std::vector<std::string> v;
    idisplay::xProgramInfo p;
    for (uint16_t i = 0; s.entry(i, p); ++i) v.push_back(p.name);
    return v;
}

void testStore() {
    std::printf("the store\n");
    Rig r;
    CHECK(r.start());
    upy::LittleFsProgramStore::Config c;
    c.maxBytes = 20000;
    upy::LittleFsProgramStore s(r.fs, c);
    CHECK(names(s).empty());
    PR res;
    CHECK(get(s, "pump", &res).empty() && res == PR::NotFound);

    const auto a = pattern(5000, 1), b = pattern(777, 2);
    CHECK(put(s, "pump", a) == PR::Ok && put(s, "fan_2", b) == PR::Ok);
    CHECK(r.exists("/prog/pump.mpy") && !r.exists("/prog/pump.part") && r.lock.depth == 0);
    CHECK(get(s, "pump") == a && get(s, "fan_2") == b);
    const auto n = names(s);
    CHECK(n.size() == 2);
    idisplay::xProgramInfo info;
    bool sizes = true;
    for (uint16_t i = 0; s.entry(i, info); ++i) sizes &= info.bytes == (strcmp(info.name, "pump") == 0 ? 5000u : 777u);
    CHECK(sizes);

    // Replace; the old one stays until commit.
    const auto a2 = pattern(3000, 9);
    CHECK(s.beginWrite("pump", 3000) == PR::Ok && s.write(a2.data(), 1000) == PR::Ok);
    CHECK(get(s, "pump") == a && names(s).size() == 2);   // .part isn't listed
    CHECK(s.write(a2.data() + 1000, 2000) == PR::Ok && s.commit() == PR::Ok && get(s, "pump") == a2);
    // Short, long, aborted: nothing changes.
    CHECK(s.beginWrite("pump", 100) == PR::Ok && s.write(a.data(), 50) == PR::Ok && s.commit() == PR::Failed);
    CHECK(s.beginWrite("pump", 100) == PR::Ok && s.write(a.data(), 101) == PR::Failed);
    CHECK(s.beginWrite("pump", 100) == PR::Ok && s.write(a.data(), 60) == PR::Ok);
    s.abortWrite();
    CHECK(get(s, "pump") == a2 && !r.exists("/prog/pump.part"));
    CHECK(s.write(a.data(), 1) == PR::Failed && s.commit() == PR::Failed);
    CHECK(s.beginWrite("big", 20001) == PR::NoSpace && s.beginWrite("a.b", 1) == PR::BadName);

    // Busy: the file being read can't be replaced or removed; others can.
    uint32_t sz = 0;
    CHECK(s.openRead("pump", sz) == PR::Ok && sz == 3000);
    CHECK(s.openRead("fan_2", sz) == PR::Busy);
    CHECK(s.remove("pump") == PR::Busy);
    CHECK(s.beginWrite("pump", 10) == PR::Ok && s.write(a.data(), 10) == PR::Ok && s.commit() == PR::Busy);
    CHECK(!r.exists("/prog/pump.part"));
    CHECK(put(s, "fan_2", a) == PR::Ok);
    s.closeRead();
    CHECK(get(s, "pump") == a2 && get(s, "fan_2") == a);
    CHECK(s.remove("fan_2") == PR::Ok && s.remove("fan_2") == PR::NotFound && names(s).size() == 1);

    // A stray .part (a cut) is neither listed nor in the way.
    {
        iLockGuard g(&r.lock);
        lfs_file_t f;
        uint8_t fb[LittleFsNor::kCacheBytes];
        struct lfs_file_config fc = {};
        fc.buffer = fb;
        lfs_file_opencfg(r.fs.lfs(), &f, "/prog/x.part", LFS_O_WRONLY | LFS_O_CREAT, &fc);
        lfs_file_write(r.fs.lfs(), &f, "junk", 4);
        lfs_file_close(r.fs.lfs(), &f);
        lfs_file_opencfg(r.fs.lfs(), &f, "/prog/not a name.mpy", LFS_O_WRONLY | LFS_O_CREAT, &fc);
        lfs_file_close(r.fs.lfs(), &f);
    }
    CHECK(names(s) == std::vector<std::string>{"pump"});
    CHECK(put(s, "x", b) == PR::Ok && get(s, "x") == b && !r.exists("/prog/x.part"));

    // Survives a power cycle.
    CHECK(r.restart());
    CHECK(get(s, "pump") == a2 && get(s, "x") == b);

    // Full: 6 sectors, programs until NoSpace; nothing half kept.
    Rig small(6);
    CHECK(small.start());
    upy::LittleFsProgramStore t(small.fs, c);
    int saved = 0;
    PR last = PR::Ok;
    for (int i = 0; i < 20 && last == PR::Ok; ++i) {
        char nm[16];
        snprintf(nm, sizeof nm, "p%d", i);
        last = put(t, nm, pattern(4000, (uint8_t)i));
        if (last == PR::Ok) ++saved;
    }
    CHECK(saved >= 1 && last == PR::NoSpace);
    CHECK((int)names(t).size() == saved);
    bool whole = true;
    for (int i = 0; i < saved; ++i) {
        char nm[16];
        snprintf(nm, sizeof nm, "p%d", i);
        whole &= get(t, nm) == pattern(4000, (uint8_t)i);
    }
    CHECK(whole);
    CHECK(t.remove("p0") == PR::Ok && put(t, "again", pattern(4000, 99)) == PR::Ok);
}

void testPowerCuts() {
    std::printf("a power cut at every flash operation of a replacement\n");
    const auto oldP = pattern(2500, 3), newP = pattern(4100, 4);
    int cuts = 0, oldSeen = 0, newSeen = 0, bad = 0;
    bool finished = false;
    for (long at = 0; at < 400; ++at) {
        Rig r;
        if (!r.start()) { ++bad; break; }
        upy::LittleFsProgramStore s(r.fs, upy::LittleFsProgramStore::Config());
        if (put(s, "pump", oldP) != PR::Ok) { ++bad; break; }
        r.chip.cutAfter = at;
        const PR res = put(s, "pump", newP);
        const bool cut = r.chip.dead;
        if (!r.restart()) { ++bad; std::printf("  cut %ld: no mount\n", at); continue; }
        const auto back = get(s, "pump");
        const auto n = names(s);
        if (!cut) {                        // the whole upload ran: done
            if (res != PR::Ok || back != newP) ++bad;
            finished = true;
            break;
        }
        ++cuts;
        if (back == oldP) ++oldSeen;
        else if (back == newP) ++newSeen;
        else { ++bad; std::printf("  cut %ld: %zu bytes\n", at, back.size()); }
        if (n != std::vector<std::string>{"pump"}) ++bad;
        if (put(s, "pump", newP) != PR::Ok || get(s, "pump") != newP) ++bad;   // and it works after
    }
    std::printf("  %d cuts: old %d, new %d\n", cuts, oldSeen, newSeen);
    // The rename is the last thing written: every cut before it leaves the
    // old program (new ones only if LittleFS ever writes after it).
    CHECK(bad == 0 && cuts > 10 && finished && oldSeen + newSeen == cuts && oldSeen > 0);
}

void testRun() {
    std::printf("a program run from the flash\n");
    static Rig r;
    CHECK(r.start());
    static upy::LittleFsProgramStore s(r.fs, upy::LittleFsProgramStore::Config());
    static std::string out;
    static std::mutex om;
    alignas(16) static uint8_t heap[32 * 1024];
    upy::xMpThread::Config c;
    c.store = &s;
    c.runner.print = [](void*, const char* p, size_t n) { std::lock_guard<std::mutex> lk(om); out.append(p, n); };
    c.runner.fatal = [](void*, const char* what) { std::printf("FATAL %s\n", what); std::abort(); };
    c.heap = heap;
    c.heapBytes = sizeof heap;
    c.stackBytes = 256 * 1024;
    static upy::xMpThread t(c);
    static upy::ProgramConsole con(s, t);
    CHECK(t.begin());
    // Uploaded through the console as the shell would.
    CHECK(con.beginUpload("hello", sizeof mpy_hello) == PR::Ok);
    for (size_t at = 0; at < sizeof mpy_hello; at += 48)
        con.uploadData(mpy_hello + at, std::min<size_t>(48, sizeof mpy_hello - at));
    CHECK(con.finishUpload() == PR::Ok);
    CHECK(con.run("hello") == PR::Ok);
    upy::RunnerStatus st;
    for (int i = 0; i < 5000; ++i) {
        t.status(st);
        if (st.ranBefore && st.state == upy::RunnerStatus::State::Idle) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::lock_guard<std::mutex> lk(om);
    CHECK(st.ranBefore && st.last == upy::Result::Done && out.find("hello 285") != std::string::npos);
    CHECK(r.lock.depth == 0);
}

}  // namespace

int main() {
    testStore();
    testPowerCuts();
    testRun();
    std::printf("upy_lfs_test: %d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);
}
