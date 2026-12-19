// upy_test: MicroPython's embed port with our configuration, the plc and
// barcode modules, re with our {m,n} rewrite and step budget, and
// upy::Runner, running programs precompiled by mpy-cross 1.24.1
// (test/programs/*.py -> test/programs_mpy.h, tools/mpy_to_header.py).
//
//   cmake -S iMicroPython -B build -DSENSOR_FW_BUILD_TESTS=ON
//   cmake --build build && ./build/upy_test
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "MpRunner.h"
#include "programs_mpy.h"

using idisplay::xTagValue;

// MicroPython's VM-abort flag is a plain bool written by another thread (by
// design: its ports set it from an interrupt; a byte store is atomic on the
// MCU). ThreadSanitizer is told about that one, and only that one.
extern "C" const char* __tsan_default_suppressions() {
    return "race:mp_sched_vm_abort\n";
}

// MicroPython's stack check measures from a local's address; ASan's "fake
// stack" (stack-use-after-return detection) puts locals elsewhere, so every
// call would look a mile deep.
extern "C" const char* __asan_default_options() {
    return "detect_stack_use_after_return=0";
}

static int g_checks = 0, g_failed = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failed; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

namespace {

struct TestTags : idisplay::iTagSource {
    struct Tag {
        std::string name;
        xTagValue value;
        bool readable;
        bool writable;
        uint32_t readCostMs;   // moves the test's clock: slow work
    };
    std::vector<Tag> tags;
    std::atomic<uint32_t>* clock = nullptr;

    void add(const char* n, xTagValue v, bool readable = true, bool writable = true, uint32_t cost = 0) {
        tags.push_back(Tag{n, v, readable, writable, cost});
    }
    Tag* get(const char* n) {
        for (auto& t : tags) if (t.name == n) return &t;
        return nullptr;
    }
    int32_t find(const char* name) override {
        for (size_t i = 0; i < tags.size(); ++i) if (tags[i].name == name) return int32_t(i);
        return -1;
    }
    bool read(int32_t h, xTagValue& out) override {
        Tag& t = tags[size_t(h)];
        if (clock != nullptr) *clock += t.readCostMs;
        if (!t.readable) return false;
        out = t.value;
        return true;
    }
    bool write(int32_t h, const xTagValue& v) override {
        Tag& t = tags[size_t(h)];
        if (!t.writable) return false;
        t.value = v;
        return true;
    }
};

// One program's world: its clock (fake or real), output and hooks.
struct World {
    bool realTime = false;
    std::atomic<uint32_t> fakeMs{1000};
    std::string out;
    std::mutex outLock;
    std::vector<std::string> writes;
    uint32_t cycles = 0;
    uint32_t sleepCalls = 0;
    bool useWake = true;
    std::mutex m;
    std::condition_variable cv;
    bool woken = false;
    TestTags tags;

    upy::Config config(uint32_t budget = 0) {
        upy::Config c;
        c.ctx = this;
        c.tags = &tags;
        tags.clock = &fakeMs;
        c.nowMs = [](void* ctx) -> uint32_t {
            World* w = static_cast<World*>(ctx);
            if (!w->realTime) return w->fakeMs.load();
            using namespace std::chrono;
            return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
        };
        c.sleepMs = [](void* ctx, uint32_t ms) {
            World* w = static_cast<World*>(ctx);
            w->sleepCalls++;
            if (!w->realTime) { w->fakeMs += ms; return; }
            std::unique_lock<std::mutex> lk(w->m);
            w->cv.wait_for(lk, std::chrono::milliseconds(ms), [w] { return w->woken; });
            w->woken = false;
        };
        if (useWake) {
            c.wake = [](void* ctx) {
                World* w = static_cast<World*>(ctx);
                std::lock_guard<std::mutex> lk(w->m);
                w->woken = true;
                w->cv.notify_all();
            };
        }
        c.print = [](void* ctx, const char* s, size_t n) {
            World* w = static_cast<World*>(ctx);
            std::lock_guard<std::mutex> lk(w->outLock);
            w->out.append(s, n);
        };
        c.onWrite = [](void* ctx, const char* name, const xTagValue& v, bool ok) {
            World* w = static_cast<World*>(ctx);
            char line[96];
            std::snprintf(line, sizeof line, "%s=%s%.17g %s", name,
                          v.kind == xTagValue::Kind::Bool ? "bool:" : "",
                          v.kind == xTagValue::Kind::Bool ? double(v.b) : v.number, ok ? "ok" : "refused");
            w->writes.push_back(line);
        };
        c.onCycle = [](void* ctx) { static_cast<World*>(ctx)->cycles++; };
        c.fatal = [](void*, const char* what) { std::printf("FATAL %s\n", what); std::abort(); };
        c.cycleBudgetMs = budget;
        return c;
    }
    std::string output() {
        std::lock_guard<std::mutex> lk(outLock);
        return out;
    }
};

alignas(16) uint8_t g_heap[64 * 1024];

// Runs a program in this thread, the way the RTOS thread will.
upy::Result runHere(upy::Runner& r, const uint8_t* mpy, size_t len, size_t heapBytes = 32 * 1024,
                    size_t stackLimit = 48 * 1024) {
    // The frame's address, not a local's: under ASan locals can live on a
    // "fake stack" elsewhere, and the VM's stack check would trip at once.
    return r.run(mpy, len, g_heap, heapBytes, __builtin_frame_address(0), stackLimit);
}

// In its own thread, as on the board; returns once running() or finished.
struct Background {
    std::thread t;
    std::atomic<bool> done{false};
    upy::Result result = upy::Result::Done;
    Background(upy::Runner& r, const uint8_t* mpy, size_t len) {
        t = std::thread([this, &r, mpy, len] {
            result = runHere(r, mpy, len);
            done = true;
        });
        for (int i = 0; i < 2000 && !r.running() && !done; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    bool waitDone(int ms) {
        for (int i = 0; i < ms && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (done) t.join();
        return done;
    }
};

bool has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

void testHello() {
    World w;
    upy::Runner r(w.config());
    CHECK(runHere(r, mpy_hello, sizeof mpy_hello) == upy::Result::Done);
    CHECK(w.output() == "hello 285 3.5 1099511627776 [2, 1] 1\nf-string 1.5 0285\n");
    CHECK(r.stats().last == upy::Result::Done);
    CHECK(r.stats().heapTotal > 30000 && r.stats().heapTotal <= 32 * 1024);
    CHECK(std::strcmp(r.lastError(), "") == 0);
    if (w.output().find("hello") == std::string::npos) std::printf("output: %s\n", w.output().c_str());
}

void testTags() {
    World w;
    w.tags.add("count", xTagValue::num(41));
    w.tags.add("setpoint", xTagValue::num(72.5));
    w.tags.add("run", xTagValue::boolean(false));
    w.tags.add("broken", xTagValue::num(1), false);
    w.tags.add("big", xTagValue::num(1099511627776.0));
    w.tags.add("ro", xTagValue::num(3), true, false);
    upy::Runner r(w.config());
    CHECK(runHere(r, mpy_tags, sizeof mpy_tags) == upy::Result::Done);
    const char* expect =
        "read 41 72.5 False None None\n"
        "types int float\n"
        "big 1099511627776\n"
        "set True True True False\n"
        "set big True\n"
        "overflow int too big for a tag\n"
        "typeerror a tag takes a bool, an int or a float\n"
        "valueerror no tag 'missing'\n"
        "write unknown False\n"
        "Tag('count') count\n";
    CHECK(w.output() == expect);
    if (w.output() != expect) std::printf("output:\n%s\n", w.output().c_str());
    CHECK(w.tags.get("count")->value.number == 42);
    CHECK(w.tags.get("setpoint")->value.number == 0.1);     // a double all the way
    CHECK(w.tags.get("run")->value.kind == xTagValue::Kind::Bool && w.tags.get("run")->value.b);
    CHECK(w.tags.get("ro")->value.number == 3);
    CHECK(w.tags.get("big")->value.number == 1125899906842625.0);   // 2^50 + 1, exact
    // Every write reached the audit, refused ones too; raised ones never left Python.
    CHECK(w.writes.size() == 5);
    CHECK(w.writes.size() == 5 && w.writes[3] == "ro=5 refused");
    CHECK(w.writes.size() == 5 && w.writes[2] == "run=bool:1 ok");
    CHECK(r.stats().writes == 5 && r.stats().writesRefused == 1);
}

void testPasses() {
    World w;
    w.tags.add("slow", xTagValue::num(0), true, true, 30);
    upy::Runner r(w.config(20));
    CHECK(runHere(r, mpy_passes, sizeof mpy_passes) == upy::Result::Done);
    CHECK(r.stats().passes == 10);
    CHECK(w.cycles == 10);
    CHECK(r.stats().overruns == 3);          // the sleeps aren't counted
    CHECK(r.stats().longestPassMs == 30);
    CHECK(r.stats().lastPassMs == 0);
    std::string o = w.output();
    CHECK(has(o, "[upy] pass 30 ms, over the budget of 20 ms\r\n"));
    CHECK(has(o, "[upy] 2 more passes over the budget\r\n"));     // rate-limited, summed at the end
    CHECK(w.sleepCalls == 10);

    // Without a budget nothing is logged.
    World w2;
    w2.tags.add("slow", xTagValue::num(0), true, true, 30);
    upy::Runner r2(w2.config(0));
    CHECK(runHere(r2, mpy_passes, sizeof mpy_passes) == upy::Result::Done);
    CHECK(r2.stats().overruns == 0 && r2.stats().longestPassMs == 30);
    CHECK(w2.output().empty());
}

void testStops() {
    const struct { const uint8_t* p; size_t n; const char* name; } progs[] = {
        { mpy_spin, sizeof mpy_spin, "spin" },
        { mpy_stubborn, sizeof mpy_stubborn, "stubborn" },
        { mpy_sleeper, sizeof mpy_sleeper, "sleeper" },
    };
    for (bool wake : { true, false }) {
        for (auto& pg : progs) {
            World w;
            w.realTime = true;
            w.useWake = wake;
            upy::Runner r(w.config());
            Background bg(r, pg.p, pg.n);
            CHECK(r.running());
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            CHECK(!bg.done);
            auto t0 = std::chrono::steady_clock::now();
            r.requestStop();
            bool ended = bg.waitDone(2000);
            CHECK(ended);
            if (!ended) { std::printf("%s didn't stop\n", pg.name); std::abort(); }
            auto took = std::chrono::steady_clock::now() - t0;
            // Well under the 60 s sleep; slack for the sanitizers.
            CHECK(took < std::chrono::milliseconds(wake ? 300 : 400));
            CHECK(bg.result == upy::Result::Stopped);
            CHECK(!r.running());
        }
    }
}

void testFailures() {
    {
        World w;
        upy::Runner r(w.config());
        CHECK(runHere(r, mpy_error, sizeof mpy_error) == upy::Result::Error);
        std::string o = w.output();
        CHECK(has(o, "before\n") && !has(o, "never"));
        CHECK(has(r.lastError(), "ZeroDivisionError"));
        CHECK(has(r.lastError(), "File \"error.py\", line 2"));
        CHECK(has(r.lastError(), "line 5"));
    }
    {
        World w;
        upy::Runner r(w.config());
        CHECK(runHere(r, mpy_memory, sizeof mpy_memory, 16 * 1024) == upy::Result::NoMemory);
        CHECK(has(r.lastError(), "MemoryError"));
        CHECK(r.stats().heapUsed > 14 * 1024);
    }
    {
        World w;
        upy::Runner r(w.config());
        CHECK(runHere(r, mpy_recurse, sizeof mpy_recurse) == upy::Result::Error);
        CHECK(has(r.lastError(), "maximum recursion depth exceeded"));
    }
    {
        World w;
        upy::Runner r(w.config());
        CHECK(runHere(r, mpy_exits, sizeof mpy_exits) == upy::Result::Done);
        CHECK(w.output() == "leaving\n");
    }
    {
        World w;
        upy::Runner r(w.config());
        uint8_t junk[64];
        for (size_t i = 0; i < sizeof junk; ++i) junk[i] = uint8_t(i * 37 + 5);
        CHECK(runHere(r, junk, sizeof junk) == upy::Result::BadProgram);
        CHECK(runHere(r, mpy_hello, sizeof mpy_hello / 2) == upy::Result::BadProgram);
        CHECK(has(r.lastError(), "the program is cut short"));   // not a hang
        CHECK(has(w.output(), "can't load the program"));
        // A .mpy for another version (the header's second byte): refused,
        // with MicroPython's reason.
        std::vector<uint8_t> v5(mpy_hello, mpy_hello + sizeof mpy_hello);
        CHECK(v5.size() > 4 && v5[0] == 'M' && v5[1] == 6);
        v5[1] = 5;
        CHECK(runHere(r, v5.data(), v5.size()) == upy::Result::BadProgram);
        CHECK(has(w.output(), "incompatible .mpy"));
        // The VM is whole again for the next program.
        CHECK(runHere(r, mpy_hello, sizeof mpy_hello) == upy::Result::Done);
        CHECK(has(w.output(), "hello 285"));
        CHECK(r.stats().runs == 4);
    }
}

void testMisc() {
    World w;
    upy::Runner r(w.config());
    CHECK(runHere(r, mpy_ticks, sizeof mpy_ticks) == upy::Result::Done);
    CHECK(w.output() == "ticks 1000 21 -21 0\n");

    // Each run starts with fresh globals.
    World w2;
    upy::Runner r2(w2.config());
    CHECK(runHere(r2, mpy_globals1, sizeof mpy_globals1) == upy::Result::Done);
    CHECK(runHere(r2, mpy_globals2, sizeof mpy_globals2) == upy::Result::Done);
    CHECK(w2.output() == "set leftover\nfresh globals\n");

    // A stop with nothing running is forgotten.
    r2.requestStop();
    CHECK(runHere(r2, mpy_ticks, sizeof mpy_ticks) == upy::Result::Done);

    // One VM: a second program while one runs is refused, the first untouched.
    World w3;
    w3.realTime = true;
    upy::Runner r3(w3.config());
    Background bg(r3, mpy_spin, sizeof mpy_spin);
    upy::Runner other(w2.config());
    CHECK(other.run(mpy_hello, sizeof mpy_hello, g_heap + 48 * 1024, 16 * 1024,
                    __builtin_frame_address(0), 32 * 1024) == upy::Result::Busy);
    CHECK(r3.running());
    r3.requestStop();
    CHECK(bg.waitDone(2000));
    CHECK(bg.result == upy::Result::Stopped);
    CHECK(runHere(r3, mpy_hello, sizeof mpy_hello) == upy::Result::Done);
}

// Codes for the barcode module, as a vision node's filter would hand them.
struct TestCodes : upy::iCodeSource {
    struct In {
        std::string format, text;
        uint32_t seq, trigger, tMs;
        uint64_t utcMs;
        bool truncated;
    };
    std::vector<In> queue;
    size_t at = 0;
    std::vector<std::pair<uint32_t, std::string>> accepted;
    std::vector<uint32_t> waits;
    In held;
    uint32_t nextToken = 100;
    std::atomic<uint32_t>* clock = nullptr;   // the fake clock, moved by a wait that finds nothing

    bool next(upy::Code& out, uint32_t waitMs) override {
        waits.push_back(waitMs);
        if (at >= queue.size()) {
            if (clock != nullptr) *clock += waitMs;
            return false;
        }
        held = queue[at++];
        out.token = nextToken++;
        out.seq = held.seq;
        out.trigger = held.trigger;
        out.tMs = held.tMs;
        out.utcMs = held.utcMs;
        out.format = held.format.c_str();
        out.text = held.text.data();
        out.len = held.text.size();
        out.truncated = held.truncated;
        return true;
    }
    bool accept(uint32_t token, const char* label) override {
        for (auto& a : accepted) if (a.first == token) return false;   // once
        accepted.emplace_back(token, label);
        return true;
    }
};

void testRegex() {
    World w;
    upy::Runner r(w.config());
    CHECK(runHere(r, mpy_regex, sizeof mpy_regex) == upy::Result::Done);
    const char* expect =
        "ean True True\n"
        "groups ('12', 'ABC', '7') (3, 6) 6 7\n"
        "range [True, True, False, False, False]\n"
        "open True False\n"
        "lazy a aaa\n"
        "inside 123\n"
        "literal True\n"
        "search 1234\n"
        "sub ##7\n"
        "split ['a', 'b', 'c']\n"
        "gs1 True\n"
        "refused {3} error in regex: nothing to repeat\n"
        "refused a{2}* error in regex: multiple repeat\n"
        "refused a** error in regex: multiple repeat\n"
        "refused (a){1,2} error in regex: a capturing group can't take {m,n}: use (?:...)\n"
        "refused (a){3} error in regex: a capturing group can't take {m,n}: use (?:...)\n"
        "refused a{3,1} error in regex: min repeat greater than max repeat\n"
        "refused a{1001} error in regex: repeat count too big\n"
        "refused (?=a) error in regex: only (?:...) groups are supported\n"
        "refused (a error in regex: unbalanced parenthesis\n"
        "refused a) error in regex: unbalanced parenthesis\n"
        "refused [ab error in regex: unterminated character set\n"
        "refused a\\ error in regex: trailing backslash\n";
    CHECK(w.output() == expect);
    if (w.output() != expect) std::printf("output:\n%s\n", w.output().c_str());
}

void testRegexBudget() {
    World w;
    upy::Config c = w.config();
    c.regexMaxSteps = 20000;
    upy::Runner r(c);
    auto t0 = std::chrono::steady_clock::now();
    CHECK(runHere(r, mpy_budget, sizeof mpy_budget) == upy::Result::Done);
    auto took = std::chrono::steady_clock::now() - t0;
    const char* expect = "budget regex step budget exceeded\nstill True\nempty loop RuntimeError\n";
    CHECK(w.output() == expect);
    if (w.output() != expect) std::printf("output:\n%s\n", w.output().c_str());
    CHECK(took < std::chrono::seconds(2));

    // A bigger budget: the same backtracking runs longer before it stops
    // (the default, 100000, is used when the config gives 0).
    World w2;
    upy::Runner r2(w2.config());
    CHECK(runHere(r2, mpy_budget, sizeof mpy_budget) == upy::Result::Done);
    CHECK(has(w2.output(), "budget regex step budget exceeded"));
}

void testCodes() {
    World w;
    TestCodes codes;
    codes.clock = &w.fakeMs;
    codes.queue.push_back({"EAN-13", "4006381333931", 1, 0, 2000, 1766000000000ull, false});
    codes.queue.push_back({"Code128", "LOT-42", 2, 0, 2100, 0, false});
    codes.queue.push_back({"EAN-13", "4006381333948", 3, 7, 2200, 1766000000200ull, true});
    upy::Config c = w.config();
    c.codes = &codes;
    c.sliceMs = 100;
    upy::Runner r(c);
    CHECK(runHere(r, mpy_codes, sizeof mpy_codes) == upy::Result::Done);
    const char* expect =
        "code EAN-13 4006381333931 1 0 2000 1766000000000 False\n"
        "Code(format='EAN-13', text='4006381333931')\n"
        "accept True\n"
        "code Code128 LOT-42 2 0 2100 0 False\n"
        "code EAN-13 4006381333948 3 7 2200 1766000000200 True\n"
        "accept True\n"
        "again False\n"
        "poll None\n"
        "read only\n"
        "typeerror accept() takes a Code from barcode.next()\n"
        "valueerror label longer than 32\n";
    CHECK(w.output() == expect);
    if (w.output() != expect) std::printf("output:\n%s\n", w.output().c_str());
    CHECK(codes.accepted.size() == 2);
    CHECK(codes.accepted.size() == 2 && codes.accepted[0] == std::make_pair(100u, std::string("ean")));
    CHECK(codes.accepted.size() == 2 && codes.accepted[1] == std::make_pair(102u, std::string("ean")));
    CHECK(r.stats().codesIn == 3 && r.stats().codesAccepted == 2 && r.stats().codesRefused == 1);
    // next(500) with nothing waiting: slices of sliceMs, then one last look;
    // next(0): only the look. The fake clock moves only in sleepMs, so the
    // waits here are what the Runner asked for.
    std::vector<uint32_t> tail;
    if (codes.waits.size() > 3) tail.assign(codes.waits.begin() + 3, codes.waits.end());
    if (tail.empty() || tail[0] != 100) for (uint32_t x : codes.waits) std::printf("wait %u\n", x);
    CHECK(!tail.empty() && tail[0] == 100);
    CHECK(!tail.empty() && tail.back() == 0);

    World w2;
    upy::Runner r2(w2.config());
    CHECK(runHere(r2, mpy_nocodes, sizeof mpy_nocodes) == upy::Result::Done);
    CHECK(w2.output() == "runtimeerror no barcodes in this program's host\n");
}

void testCodesTimeout() {
    World w;
    TestCodes codes;
    codes.clock = &w.fakeMs;
    upy::Config c = w.config();
    c.codes = &codes;
    c.sliceMs = 20;
    upy::Runner r(c);
    CHECK(runHere(r, mpy_nocodes, sizeof mpy_nocodes) == upy::Result::Done);
    CHECK(w.output().empty());   // nocodes.py prints only on RuntimeError
    // next(10): one wait of 10 ms, then the last look.
    CHECK(codes.waits.size() == 2 && codes.waits[0] == 10 && codes.waits[1] == 0);

    // Waiting for ever ends with a stop, quickly.
    World w2;
    w2.realTime = true;
    struct Slow : upy::iCodeSource {
        std::atomic<int> calls{0};
        bool next(upy::Code&, uint32_t waitMs) override {
            calls++;
            std::this_thread::sleep_for(std::chrono::milliseconds(waitMs));
            return false;
        }
        bool accept(uint32_t, const char*) override { return false; }
    } slow;
    upy::Config c2 = w2.config();
    c2.codes = &slow;
    upy::Runner r2(c2);
    Background bg(r2, mpy_waiter, sizeof mpy_waiter);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!bg.done && slow.calls > 2);
    auto t0 = std::chrono::steady_clock::now();
    r2.requestStop();
    CHECK(bg.waitDone(2000));
    CHECK(bg.result == upy::Result::Stopped);
    CHECK(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(300));
    CHECK(!has(w2.output(), "never"));
}

} // namespace

int main() {
    testHello();
    testTags();
    testPasses();
    testStops();
    testFailures();
    testMisc();
    testRegex();
    testRegexBudget();
    testCodes();
    testCodesTimeout();
    std::printf("upy_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
