// vision_script_test: ScriptFilter, the customer's MicroPython program
// between the barcode node and the cloud. First the filter on its own (the
// queue, the held codes, numbering, closing), then with iMicroPython's
// Runner running the scripts in test/scripts (compiled into scripts_mpy.h by
// test/scripts/build.sh) against codes as the node reports them.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "MpRunner.h"
#include "ScriptFilter.h"
#include "scripts_mpy.h"

using namespace vision;

extern "C" const char* __tsan_default_suppressions() { return "race:mp_sched_vm_abort\n"; }
extern "C" const char* __asan_default_options() { return "detect_stack_use_after_return=0"; }

static int g_checks = 0, g_failed = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL %s\n", what);
    }
}

namespace {

struct Capture : iBarcodeSink {
    std::mutex                m;
    std::vector<BarcodeEvent> events;
    void onEvent(const BarcodeEvent& e) override {
        std::lock_guard<std::mutex> lk(m);
        events.push_back(e);
    }
    std::vector<BarcodeEvent> got() {
        std::lock_guard<std::mutex> lk(m);
        return events;
    }
};

BarcodeEvent readEvent(uint32_t seq, BarcodeFormat f, const char* text, uint32_t trigger = 0) {
    BarcodeEvent e;
    e.type = EventType::Read;
    e.seq = seq;
    e.trigger = trigger;
    e.tMs = 1000 + seq;
    e.utcMs = 1797508496000ull + seq;
    e.read.format = f;
    e.read.setText(text, std::strlen(text));
    return e;
}

BarcodeEvent noRead(uint32_t seq, uint32_t trigger) {
    BarcodeEvent e;
    e.type = EventType::NoRead;
    e.seq = seq;
    e.trigger = trigger;
    return e;
}

void testAlone() {
    Capture out;
    ScriptFilter::Config c;
    c.queueEvents = 2;
    c.heldEvents = 3;
    ScriptFilter f(out, c);
    upy::Code code;

    // Closed: nothing read goes on unfiltered; a NoRead does, numbered.
    f.onEvent(readEvent(1, BarcodeFormat::EAN13, "4006381333931"));
    f.onEvent(noRead(2, 5));
    check(f.stats().closed == 1 && f.stats().queue == 0, "closed: a read is dropped and counted");
    check(out.got().size() == 1 && out.got()[0].type == EventType::NoRead && out.got()[0].seq == 1 &&
              out.got()[0].trigger == 5,
          "a NoRead goes on at once, numbered from 1");
    check(!f.next(code, 0), "closed: nothing for the program");

    // Open: queued in order; a full queue drops the newest.
    f.setOpen(true);
    f.onEvent(readEvent(3, BarcodeFormat::EAN13, "4006381333931"));
    f.onEvent(readEvent(4, BarcodeFormat::Code128, "BOX-1"));
    f.onEvent(readEvent(5, BarcodeFormat::QRCode, "dropped"));
    check(f.stats().queued == 2 && f.stats().dropped == 1 && f.stats().queuePeak == 2, "queue of 2: the third dropped");

    check(f.next(code, 0), "the program takes the first");
    check(code.seq == 3 && code.len == 13 && std::memcmp(code.text, "4006381333931", 13) == 0 &&
              std::strcmp(code.format, "EAN-13") == 0 && code.tMs == 1003 && code.utcMs == 1797508496003ull &&
              code.token != 0,
          "its fields as the node gave them");
    const uint32_t t1 = code.token;
    check(f.next(code, 0) && code.seq == 4, "then the second");
    const uint32_t t2 = code.token;
    check(!f.next(code, 0), "then nothing");

    check(f.accept(t2, "lot"), "accept the second first");
    check(f.accept(t1, ""), "then the first, no label");
    check(!f.accept(t1, "again"), "not twice");
    check(!f.accept(0, "x") && !f.accept(t2 + 100, "x"), "not a token never given");
    std::vector<BarcodeEvent> g = out.got();
    check(g.size() == 3 && g[1].seq == 2 && std::strcmp(g[1].label, "lot") == 0 &&
              std::strcmp(g[1].read.text, "BOX-1") == 0,
          "sent on in the program's order, numbered on, labelled");
    check(g.size() == 3 && g[2].seq == 3 && g[2].label[0] == '\0', "the next number, no label");

    // Only the last heldEvents codes can be accepted.
    uint32_t tokens[4];
    for (int i = 0; i < 4; ++i) {
        f.onEvent(readEvent(10 + i, BarcodeFormat::EAN13, "4006381333931"));
        check(f.next(code, 0), "taken");
        tokens[i] = code.token;
    }
    check(!f.accept(tokens[0], "old"), "a code heldEvents back is gone");
    check(f.accept(tokens[3], "new"), "the newest is there");
    check(f.stats().refused == 4, "refusals counted");

    // A label past kMaxLabel is cut (the module refuses one first).
    f.onEvent(readEvent(20, BarcodeFormat::EAN13, "4006381333931"));
    check(f.next(code, 0), "taken");
    std::string longLabel(40, 'L');
    check(f.accept(code.token, longLabel.c_str()), "a long label");
    g = out.got();
    check(std::strlen(g.back().label) == kMaxLabel, "cut at kMaxLabel");

    // A wait ends when a code comes, or on wake().
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        f.onEvent(readEvent(30, BarcodeFormat::EAN13, "4006381333931"));
    });
    auto t0 = std::chrono::steady_clock::now();
    check(f.next(code, 2000) && code.seq == 30, "a waiting next() gets the code");
    check(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1000), "as it comes");
    later.join();
    std::thread waker([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        f.wake();
    });
    t0 = std::chrono::steady_clock::now();
    check(!f.next(code, 5000), "wake() ends a wait with nothing");
    check(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(2000), "at once");
    waker.join();

    // Closing drops what waits.
    f.onEvent(readEvent(40, BarcodeFormat::EAN13, "4006381333931"));
    const uint32_t closedBefore = f.stats().closed;
    f.setOpen(false);
    check(f.stats().closed == closedBefore + 1 && f.stats().queue == 0 && !f.next(code, 0),
          "closing drops the queue, counted");
}

// The Runner on its own thread, as barcode_node runs it.
struct Script {
    ScriptFilter&           filter;
    std::mutex              outLock;
    std::string             out;
    upy::Config             cfg;
    std::unique_ptr<upy::Runner> runner;
    std::thread             t;
    std::atomic<bool>       done{false};
    upy::Result             result = upy::Result::Done;
    std::unique_ptr<uint64_t[]> heap{new uint64_t[256 * 1024 / 8]};

    Script(ScriptFilter& f, const uint8_t* mpy, size_t len, uint32_t regexSteps = 0) : filter(f) {
        cfg.ctx = this;
        cfg.codes = &filter;
        cfg.regexMaxSteps = regexSteps;
        cfg.nowMs = [](void*) -> uint32_t {
            using namespace std::chrono;
            return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
        };
        cfg.sleepMs = [](void*, uint32_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
        cfg.print = [](void* ctx, const char* s, size_t n) {
            Script* self = static_cast<Script*>(ctx);
            std::lock_guard<std::mutex> lk(self->outLock);
            self->out.append(s, n);
        };
        cfg.fatal = [](void*, const char* what) {
            std::printf("FATAL %s\n", what);
            std::abort();
        };
        runner.reset(new upy::Runner(cfg));
        filter.setOpen(true);
        t = std::thread([this, mpy, len] {
            result = runner->run(mpy, len, heap.get(), 256 * 1024, __builtin_frame_address(0), 512 * 1024);
            filter.setOpen(false);
            done = true;
        });
    }
    void stop() {
        runner->requestStop();
        filter.wake();
        t.join();
    }
    bool waitDone(int ms) {
        for (int i = 0; i < ms && !done; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (done) t.join();
        return done;
    }
    std::string output() {
        std::lock_guard<std::mutex> lk(outLock);
        return out;
    }
};

bool waitFor(Capture& c, size_t n, int ms) {
    for (int i = 0; i < ms; ++i) {
        if (c.got().size() >= n) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return c.got().size() >= n;
}

void testGtinLot() {
    Capture out;
    ScriptFilter f(out, ScriptFilter::Config());
    Script s(f, mpy_gtin_lot, sizeof mpy_gtin_lot);
    const struct { BarcodeFormat f; const char* text; const char* label; } codes[] = {
        {BarcodeFormat::EAN13, "4006381333931", "gtin"},
        {BarcodeFormat::UPCA, "036000291452", "gtin"},
        {BarcodeFormat::EAN8, "96385074", nullptr},
        {BarcodeFormat::Code128, "BOX-0001/Lot 7", "lot"},
        {BarcodeFormat::Code39, "VISION-39", nullptr},
        {BarcodeFormat::ITF, "00012345678905", "gtin"},
        {BarcodeFormat::QRCode, "PALLET-77", "lot"},
        {BarcodeFormat::QRCode, "4006381333931x", nullptr},
    };
    uint32_t seq = 0;
    for (const auto& c : codes) {
        f.onEvent(readEvent(++seq, c.f, c.text));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    f.onEvent(noRead(++seq, 0));
    check(waitFor(out, 6, 3000), "five accepted and the NoRead arrive");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::vector<BarcodeEvent> g = out.got();
    std::vector<std::string> want, have;
    for (const auto& c : codes)
        if (c.label) want.push_back(std::string(c.text) + "|" + c.label);
    for (const auto& e : g)
        if (e.type == EventType::Read) have.push_back(std::string(e.read.text) + "|" + e.label);
    check(have == want, "the GTINs and lots, labelled, in order");
    if (have != want)
        for (const auto& h : have) std::printf("  got %s\n", h.c_str());
    bool numbered = true;
    for (size_t i = 0; i < g.size(); ++i) numbered = numbered && g[i].seq == i + 1;
    check(numbered && g.size() == 6, "numbered 1..6 with the NoRead among them");
    const std::string o = s.output();
    check(o.find("passed over EAN-8 96385074\n") != std::string::npos &&
              o.find("passed over QRCode 4006381333931x\n") != std::string::npos,
          "the program saw the rest");
    check(f.stats().taken == 8 && f.stats().accepted == 5, "taken 8, accepted 5");
    check(!s.done, "still waiting for codes");
    auto t0 = std::chrono::steady_clock::now();
    s.stop();
    check(s.result == upy::Result::Stopped, "stopped");
    check(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500), "promptly");
    check(!f.isOpen(), "closed once it ended");
    check(s.runner->stats().codesIn == 8 && s.runner->stats().codesAccepted == 5, "the runner's counts");
}

void testFails() {
    Capture out;
    ScriptFilter f(out, ScriptFilter::Config());
    Script s(f, mpy_fails, sizeof mpy_fails);
    f.onEvent(readEvent(1, BarcodeFormat::EAN13, "4006381333931"));
    check(s.waitDone(3000), "the program ends");
    check(s.result == upy::Result::Error, "in an error");
    check(std::string(s.runner->lastError()).find("ZeroDivisionError") != std::string::npos, "the traceback kept");
    check(out.got().size() == 1, "what it accepted before went on");
    f.onEvent(readEvent(2, BarcodeFormat::EAN13, "4006381333931"));
    check(out.got().size() == 1 && f.stats().closed == 1, "after it, reads are dropped, not sent unfiltered");
}

void testBacktrack() {
    Capture out;
    ScriptFilter f(out, ScriptFilter::Config());
    Script s(f, mpy_backtrack, sizeof mpy_backtrack, 20000);
    f.onEvent(readEvent(1, BarcodeFormat::EAN13, "4006381333931"));
    f.onEvent(readEvent(2, BarcodeFormat::Code128, "1234567890123456789012345678901234x"));
    f.onEvent(readEvent(3, BarcodeFormat::ITF, "00012345678905"));
    check(waitFor(out, 2, 5000), "the codes that match go on");
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::vector<BarcodeEvent> g = out.got();
    check(g.size() == 2 && std::strcmp(g[0].read.text, "4006381333931") == 0 &&
              std::strcmp(g[1].read.text, "00012345678905") == 0,
          "the miss that backtracks is given up, the next code still read");
    check(s.output().find("gave up on 1234567890123456789012345678901234x regex step budget exceeded") !=
              std::string::npos,
          "the program was told");
    s.stop();
}

}  // namespace

int main() {
    testAlone();
    testGtinLot();
    testFails();
    testBacktrack();
    std::printf("vision_script_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
