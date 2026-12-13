// upy_thread_test: upy::xMpThread (the program thread) on a stand-in
// CMSIS-RTOS2 of std::threads (test/stub/cmsis_os2.h), with programs in a
// RAM store, and upy::ProgramConsole (xShell's `prog` commands) over both.
//
// Starts, ends, stops (one asked at every moment, 300 times over), a
// program that can't be opened or read, a file replaced while its program
// runs, the idle check-in, a 32768 Hz tick, and the console's status lines.
//
//   cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON
//   cmake --build build && ./build/upy_thread_test
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "ProgramConsole.h"
#include "cmsis_os2.h"
#include "programs_mpy.h"
#include "xMpThread.h"

using idisplay::xTagValue;
using PR = idisplay::iPrograms::Result;
using State = upy::RunnerStatus::State;

extern "C" const char* __tsan_default_suppressions() { return "race:mp_sched_vm_abort\n"; }
extern "C" const char* __asan_default_options() { return "detect_stack_use_after_return=0"; }

static int g_checks = 0, g_failed = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

namespace {

void sleepMs(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

// Programs in RAM, with the rules a store keeps (one reader, one writer; the
// file being read can't be replaced or removed), read in small pieces, and
// faults on request.
struct RamStore : upy::iProgramStore {
    std::mutex m;
    std::map<std::string, std::vector<uint8_t>> files;
    std::string reading, writing;
    std::vector<uint8_t> rdata, wdata;
    size_t rat = 0;
    uint32_t wbytes = 0;
    std::atomic<int> failReadAfter{-1};   // bytes read before read() fails (-1 never)
    std::atomic<int> readDelayMs{0};      // each read() sleeps (a slow flash)
    std::atomic<int> opens{0}, closes{0};

    void put(const char* name, const uint8_t* p, size_t n) {
        std::lock_guard<std::mutex> lk(m);
        files[name] = std::vector<uint8_t>(p, p + n);
    }
    bool entry(uint16_t i, idisplay::xProgramInfo& out) override {
        std::lock_guard<std::mutex> lk(m);
        uint16_t k = 0;
        for (auto& f : files) {
            if (k++ != i) continue;
            strcpy(out.name, f.first.c_str());
            out.bytes = (uint32_t)f.second.size();
            return true;
        }
        return false;
    }
    Result openRead(const char* name, uint32_t& bytes) override {
        std::lock_guard<std::mutex> lk(m);
        if (!reading.empty()) return Result::Busy;
        auto it = files.find(name);
        if (it == files.end()) return Result::NotFound;
        reading = name;
        rdata = it->second;
        rat = 0;
        bytes = (uint32_t)rdata.size();
        ++opens;
        return Result::Ok;
    }
    int read(uint8_t* buf, size_t cap) override {
        if (readDelayMs) sleepMs(readDelayMs);
        std::lock_guard<std::mutex> lk(m);
        if (reading.empty()) return -1;
        if (failReadAfter >= 0 && rat >= (size_t)failReadAfter) return -5;
        size_t n = std::min<size_t>(std::min<size_t>(cap, 7), rdata.size() - rat);   // odd pieces
        memcpy(buf, rdata.data() + rat, n);
        rat += n;
        return (int)n;
    }
    void closeRead() override {
        std::lock_guard<std::mutex> lk(m);
        if (!reading.empty()) ++closes;
        reading.clear();
    }
    Result beginWrite(const char* name, uint32_t bytes) override {
        std::lock_guard<std::mutex> lk(m);
        writing = name;
        wdata.clear();
        wbytes = bytes;
        return Result::Ok;
    }
    Result write(const uint8_t* p, size_t n) override {
        std::lock_guard<std::mutex> lk(m);
        if (writing.empty()) return Result::Failed;
        wdata.insert(wdata.end(), p, p + n);
        return Result::Ok;
    }
    Result commit() override {
        std::lock_guard<std::mutex> lk(m);
        if (writing.empty() || wdata.size() != wbytes) return Result::Failed;
        if (reading == writing) { writing.clear(); return Result::Busy; }
        files[writing] = wdata;
        writing.clear();
        return Result::Ok;
    }
    void abortWrite() override {
        std::lock_guard<std::mutex> lk(m);
        writing.clear();
    }
    Result remove(const char* name) override {
        std::lock_guard<std::mutex> lk(m);
        if (reading == name) return Result::Busy;
        return files.erase(name) ? Result::Ok : Result::NotFound;
    }
};

struct Tags : idisplay::iTagSource {
    std::mutex m;
    double count = 0;
    int32_t find(const char* name) override { return strcmp(name, "count") == 0 ? 0 : -1; }
    bool read(int32_t, xTagValue& out) override { std::lock_guard<std::mutex> lk(m); out = xTagValue::num(count); return true; }
    bool write(int32_t, const xTagValue& v) override { std::lock_guard<std::mutex> lk(m); count = v.number; return true; }
    double get() { std::lock_guard<std::mutex> lk(m); return count; }
};

struct Ends {
    std::mutex m;
    std::vector<std::string> list;   // "name result notFound"
};

struct App {
    RamStore store;
    Tags tags;
    Ends ends;
    std::mutex om;
    std::string out;
    std::atomic<uint32_t> checkIns{0};
    std::atomic<uint32_t> writes{0};
    alignas(16) uint8_t heap[48 * 1024];

    upy::xMpThread::Config config() {
        upy::xMpThread::Config c;
        c.store = &store;
        c.runner.tags = &tags;
        c.runner.ctx = this;
        c.runner.print = [](void* ctx, const char* s, size_t n) {
            App* a = static_cast<App*>(ctx);
            std::lock_guard<std::mutex> lk(a->om);
            a->out.append(s, n);
        };
        c.runner.onWrite = [](void* ctx, const char*, const xTagValue&, bool) { ++static_cast<App*>(ctx)->writes; };
        c.runner.onCycle = [](void* ctx) { ++static_cast<App*>(ctx)->checkIns; };
        c.runner.fatal = [](void*, const char* what) { std::printf("FATAL %s\n", what); std::abort(); };
        c.runner.cycleBudgetMs = 50;
        c.heap = heap;
        c.heapBytes = sizeof heap;
        c.stackBytes = 256 * 1024;      // a PC's frames; the stand-in's threads have 8 MB
        c.idleCheckMs = 50;
        c.onEnd = [](void* ctx, const char* name, upy::Result r, bool nf) {
            App* a = static_cast<App*>(ctx);
            std::lock_guard<std::mutex> lk(a->ends.m);
            a->ends.list.push_back(std::string(name) + " " + upy::resultName(r) + (nf ? " notfound" : ""));
        };
        return c;
    }
    std::string output() { std::lock_guard<std::mutex> lk(om); return out; }
    void clearOutput() { std::lock_guard<std::mutex> lk(om); out.clear(); }
    size_t endCount() { std::lock_guard<std::mutex> lk(ends.m); return ends.list.size(); }
    std::string lastEnd() { std::lock_guard<std::mutex> lk(ends.m); return ends.list.empty() ? "" : ends.list.back(); }
};

bool has(const std::string& s, const char* w) { return s.find(w) != std::string::npos; }

State stateOf(const upy::xMpThread& t) {
    upy::RunnerStatus s;
    t.status(s);
    return s.state;
}

bool waitState(const upy::xMpThread& t, State want, int ms) {
    for (int i = 0; i < ms; ++i) {
        if (stateOf(t) == want) return true;
        sleepMs(1);
    }
    return stateOf(t) == want;
}

bool waitEnds(App& a, size_t n, int ms) {
    for (int i = 0; i < ms && a.endCount() < n; ++i) sleepMs(1);
    return a.endCount() >= n;
}

std::string statusText(upy::ProgramConsole& c) {
    std::string s;
    char line[160];
    for (uint16_t i = 0; c.statusLine(i, line, sizeof line); ++i) { s += line; s += "\n"; }
    return s;
}

void testBegin() {
    std::printf("begin\n");
    App a;
    upy::xMpThread::Config c = a.config();
    c.store = nullptr;
    CHECK(!upy::xMpThread(c).begin());
    c = a.config();
    c.heap = nullptr;
    CHECK(!upy::xMpThread(c).begin());
    c = a.config();
    c.runner.fatal = nullptr;
    CHECK(!upy::xMpThread(c).begin());
    c = a.config();
    c.stackBytes = 1024;
    CHECK(!upy::xMpThread(c).begin());
    simcmsis::refuseThreads() = true;
    c = a.config();
    CHECK(!upy::xMpThread(c).begin());
    simcmsis::refuseThreads() = false;
}

void testRuns(App& a, upy::xMpThread& t, upy::ProgramConsole& con) {
    std::printf("runs\n");
    CHECK(has(statusText(con), "no program has run"));
    CHECK(t.stop() == PR::NotRunning);
    CHECK(t.start("bad name") == PR::BadName);

    // The idle thread checks in.
    const uint32_t before = a.checkIns.load();
    sleepMs(260);
    CHECK(a.checkIns.load() >= before + 3);

    // Not stored: the thread says so.
    CHECK(t.start("nope") == PR::Ok);
    CHECK(waitEnds(a, 1, 2000) && a.lastEnd() == "nope not a program this VM loads notfound");
    CHECK(waitState(t, State::Idle, 500));
    std::string st = statusText(con);
    CHECK(has(st, "last: nope, couldn't open it") && has(st, "error: no such program") && !has(st, "passes"));
    CHECK(con.run("nope") == PR::NotFound);     // the console looks first

    // Hello, to its end.
    a.store.put("hello", mpy_hello, sizeof mpy_hello);
    CHECK(con.run("hello") == PR::Ok);
    CHECK(waitEnds(a, 2, 5000) && a.lastEnd() == "hello done");
    CHECK(has(a.output(), "hello 285 3.5 1099511627776 [2, 1] 1"));
    CHECK(waitState(t, State::Idle, 500));
    st = statusText(con);
    CHECK(has(st, "last: hello, done after") && has(st, "passes 0, 0 over the budget of 50 ms") && !has(st, "error:"));
    CHECK(a.store.opens == a.store.closes);

    // An error: its last line shown.
    a.store.put("error", mpy_error, sizeof mpy_error);
    CHECK(con.run("error") == PR::Ok);
    CHECK(waitEnds(a, 3, 5000) && a.lastEnd() == "error error");
    waitState(t, State::Idle, 500);
    st = statusText(con);
    CHECK(has(st, "last: error, error after") && has(st, "error: ZeroDivisionError: divide by zero"));

    // A long runner: status while it runs, start refused, stop.
    a.store.put("counter", mpy_counter, sizeof mpy_counter);
    CHECK(con.run("counter") == PR::Ok);
    CHECK(waitState(t, State::Running, 2000));
    CHECK(con.run("hello") == PR::Running && t.start("counter") == PR::Running);
    sleepMs(150);
    st = statusText(con);
    CHECK(has(st, "program counter: running") && has(st, "tags: ") && has(st, "heap: most") && !has(st, "at the end"));
    upy::RunnerStatus s;
    t.status(s);
    CHECK(s.stats.passes >= 5 && s.stats.reads >= 5 && s.stats.writes >= 5 && a.tags.get() >= 5);
    // Its file isn't held: a new version and a removal go through while it runs.
    CHECK(a.store.reading.empty());
    CHECK(a.store.beginWrite("counter", sizeof mpy_v2) == PR::Ok &&
          a.store.write(mpy_v2, sizeof mpy_v2) == PR::Ok && a.store.commit() == PR::Ok);
    const size_t ends = a.endCount();
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(con.stop() == PR::Ok);
    CHECK(waitEnds(a, ends + 1, 2000) && a.lastEnd() == "counter stopped");
    const long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    CHECK(ms < 200);
    CHECK(waitState(t, State::Idle, 500) && t.stop() == PR::NotRunning);
    st = statusText(con);
    CHECK(has(st, "last: counter, stopped after") && !has(st, "error:"));
    a.clearOutput();
    CHECK(con.run("counter") == PR::Ok && waitEnds(a, ends + 2, 5000) && has(a.output(), "version 2"));

    // A program asleep is woken by a stop.
    a.store.put("sleeper", mpy_sleeper, sizeof mpy_sleeper);
    CHECK(con.run("sleeper") == PR::Ok && waitState(t, State::Running, 2000));
    sleepMs(30);
    const auto t1 = std::chrono::steady_clock::now();
    CHECK(con.stop() == PR::Ok && waitState(t, State::Idle, 2000));
    CHECK(std::chrono::steady_clock::now() - t1 < std::chrono::milliseconds(200));
    CHECK(a.lastEnd() == "sleeper stopped");
}

void testStopRace(App& a, upy::xMpThread& t) {
    std::printf("a stop at every moment\n");
    a.store.put("spin", mpy_spin, sizeof mpy_spin);
    a.store.put("stubborn", mpy_stubborn, sizeof mpy_stubborn);
    int stopped = 0, hung = 0;
    for (int i = 0; i < 300; ++i) {
        const size_t n = a.endCount();
        const char* prog = i % 2 ? "spin" : "stubborn";
        if (t.start(prog) != PR::Ok) { ++hung; continue; }
        // From at once to well into the run.
        const int waitUs = (i * 37) % 3000;
        if (waitUs) std::this_thread::sleep_for(std::chrono::microseconds(waitUs));
        if (t.stop() != PR::Ok) { ++hung; continue; }
        if (!waitEnds(a, n + 1, 3000)) { ++hung; std::printf("  no end after the stop at %d us\n", waitUs); break; }
        if (a.lastEnd().find("stopped") != std::string::npos) ++stopped;
        waitState(t, State::Idle, 500);
    }
    CHECK(hung == 0 && stopped == 300);
    // Busy while it stops.
    a.store.readDelayMs = 20;
    const size_t n = a.endCount();
    CHECK(t.start("spin") == PR::Ok && t.stop() == PR::Ok);
    CHECK(t.start("spin") == PR::Busy && t.stop() == PR::Ok);
    CHECK(waitEnds(a, n + 1, 5000) && waitState(t, State::Idle, 500));
    a.store.readDelayMs = 0;
    CHECK(a.store.opens == a.store.closes);
}

void testStore(App& a, upy::xMpThread& t, upy::ProgramConsole& con) {
    std::printf("the store\n");
    // A store that fails mid-load.
    a.store.put("hello", mpy_hello, sizeof mpy_hello);
    a.store.failReadAfter = 20;
    size_t n = a.endCount();
    CHECK(con.run("hello") == PR::Ok && waitEnds(a, n + 1, 3000) && a.lastEnd() == "hello not a program this VM loads");
    waitState(t, State::Idle, 500);
    const std::string bad = statusText(con);
    CHECK(has(bad, "error: can't load the program: OSError: can't read the program from the store") &&
          has(bad, "tags: 0 reads, 0 writes"));
    a.store.failReadAfter = -1;
    // Cut short.
    a.store.put("half", mpy_hello, sizeof mpy_hello / 2);
    n = a.endCount();
    CHECK(con.run("half") == PR::Ok && waitEnds(a, n + 1, 3000));
    waitState(t, State::Idle, 500);
    CHECK(has(statusText(con), "the program is cut short"));
    CHECK(a.store.opens == a.store.closes && a.store.reading.empty());

    // While it loads (slow reads), its file can't be replaced or removed.
    a.store.readDelayMs = 5;
    n = a.endCount();
    CHECK(con.run("hello") == PR::Ok);
    for (int i = 0; i < 1000 && a.store.opens == a.store.closes; ++i) sleepMs(1);
    CHECK(con.remove("hello") == PR::Busy);
    CHECK(con.beginUpload("hello", 3) == PR::Ok && con.uploadData((const uint8_t*)"abc", 3) == PR::Ok &&
          con.finishUpload() == PR::Busy);
    a.store.readDelayMs = 0;
    CHECK(waitEnds(a, n + 1, 5000) && a.lastEnd() == "hello done");
    waitState(t, State::Idle, 500);

    // Upload through the console, then run it.
    a.clearOutput();
    CHECK(con.beginUpload("v2", sizeof mpy_v2) == PR::Ok);
    CHECK(con.uploadData(mpy_v2, 10) == PR::Ok && con.uploadData(mpy_v2 + 10, sizeof mpy_v2 - 10) == PR::Ok);
    CHECK(con.finishUpload() == PR::Ok);
    idisplay::xProgramInfo info;
    bool listed = false;
    for (uint16_t i = 0; con.program(i, info); ++i) listed |= strcmp(info.name, "v2") == 0 && info.bytes == sizeof mpy_v2;
    CHECK(listed);
    n = a.endCount();
    CHECK(con.run("v2") == PR::Ok && waitEnds(a, n + 1, 3000) && has(a.output(), "version 2"));
    waitState(t, State::Idle, 500);
    CHECK(con.uploadData(mpy_v2, 3) == PR::Failed && con.finishUpload() == PR::Failed);   // none under way
    CHECK(con.beginUpload("a.b", 3) == PR::BadName && con.remove("v2") == PR::Ok && con.remove("v2") == PR::NotFound);
}

void testTicks() {
    std::printf("a 32768 Hz tick\n");
    simcmsis::tickFreq() = 32768;
    App a;
    upy::xMpThread t(a.config());
    CHECK(t.begin());
    a.store.put("napper", mpy_napper, sizeof mpy_napper);
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(t.start("napper") == PR::Ok && waitEnds(a, 1, 5000));
    const long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    const std::string out = a.output();
    int slept = -1;
    const size_t at = out.find("slept ");
    if (at != std::string::npos) slept = std::atoi(out.c_str() + at + 6);
    CHECK(slept >= 200 && slept <= 260 && ms >= 200);
    if (!(slept >= 200 && slept <= 260)) std::printf("  slept %d (%s)\n", slept, out.c_str());
    simcmsis::tickFreq() = 1000;
    sleepMs(100);       // its idle waits pick up the new tick before the next test
}

}  // namespace

int main() {
    testBegin();
    {
        static App a;
        static upy::xMpThread t(a.config());
        static upy::ProgramConsole con(a.store, t);
        CHECK(t.begin());
        testRuns(a, t, con);
        testStopRace(a, t);
        testStore(a, t, con);
    }
    testTicks();
    std::printf("upy_thread_test: %d checks, %d failed\n", g_checks, g_failed);
    std::fflush(stdout);
    std::_Exit(g_failed ? 1 : 0);    // the threads loop for ever, as on the board
}
