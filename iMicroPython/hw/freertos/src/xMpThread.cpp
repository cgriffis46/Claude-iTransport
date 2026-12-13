#include "xMpThread.h"
#include <string.h>

namespace upy {

namespace {
using State = RunnerStatus::State;
uint8_t u(State s) { return static_cast<uint8_t>(s); }

void putChars(std::atomic<char>* dst, size_t cap, const char* src) {
    size_t i = 0;
    for (; i + 1 < cap && src[i] != 0; ++i) dst[i].store(src[i], std::memory_order_relaxed);
    dst[i].store(0, std::memory_order_relaxed);
}
void getChars(char* dst, size_t cap, const std::atomic<char>* src) {
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        dst[i] = src[i].load(std::memory_order_relaxed);
        if (dst[i] == 0) return;
    }
    dst[i] = 0;
}
}  // namespace

upy::Config xMpThread::wrap(const upy::Config& app, xMpThread* self) {
    upy::Config rc = app;
    rc.ctx = self;
    rc.nowMs = nowFn;
    rc.sleepMs = sleepFn;
    rc.wake = wakeFn;
    rc.print = app.print ? printFn : nullptr;
    rc.onWrite = app.onWrite ? writeFn : nullptr;
    rc.onCycle = cycleFn;
    rc.fatal = fatalFn;
    return rc;
}

xMpThread::xMpThread(const Config& c) : cfg_(c), app_(c.runner), runner_(wrap(c.runner, this)) {
    for (auto& w : words_) w.store(0, std::memory_order_relaxed);
    putChars(error_, sizeof error_ / sizeof error_[0], "");
    putChars(shown_, sizeof shown_ / sizeof shown_[0], "");
}

bool xMpThread::begin() {
    if (cfg_.store == nullptr || cfg_.heap == nullptr || cfg_.heapBytes == 0 || app_.fatal == nullptr ||
        cfg_.stackBytes <= kStackMargin) {
        return false;
    }
    osThreadAttr_t a;
    memset(&a, 0, sizeof a);
    a.name = cfg_.threadName;
    a.stack_size = cfg_.stackBytes;
    a.stack_mem = cfg_.stackMem;
    a.cb_mem = cfg_.cbMem;
    a.cb_size = cfg_.cbSize;
    a.priority = cfg_.priority;
    thread_ = osThreadNew(entry, this, &a);
    return thread_ != nullptr;
}

iProgramRunner::PResult xMpThread::start(const char* name) {
    if (!idisplay::iPrograms::validName(name)) return PResult::BadName;
    uint8_t idle = u(State::Idle);
    if (!state_.compare_exchange_strong(idle, u(State::Starting))) {
        return idle == u(State::Stopping) ? PResult::Busy : PResult::Running;
    }
    strncpy(name_, name, idisplay::xProgramInfo::kMaxName);
    name_[idisplay::xProgramInfo::kMaxName] = 0;
    putChars(shown_, sizeof shown_ / sizeof shown_[0], name_);
    // stopReq_ is false here: the thread clears it before going Idle.
    osThreadFlagsSet(thread_, kStart);
    return PResult::Ok;
}

iProgramRunner::PResult xMpThread::stop() {
    for (;;) {
        uint8_t s = state_.load();
        if (s == u(State::Idle)) return PResult::NotRunning;
        if (s == u(State::Stopping)) return PResult::Ok;
        if (state_.compare_exchange_weak(s, u(State::Stopping))) break;
    }
    // The thread looks at stopReq_ after the runner says it runs (the
    // source's first read); requestStop() reaches it if it already runs.
    stopReq_.store(true);
    runner_.requestStop();
    return PResult::Ok;
}

void xMpThread::status(RunnerStatus& out) const {
    out = RunnerStatus();
    out.state = static_cast<State>(state_.load());
    getChars(out.program, sizeof out.program, shown_);
    out.ranBefore = ranBefore_.load();
    out.last = static_cast<Result>(last_.load());
    out.notFound = notFound_.load();
    out.startedMs = startedMs_.load(std::memory_order_relaxed);
    out.endedMs = endedMs_.load(std::memory_order_relaxed);
    out.nowMs = now();
    out.budgetMs = app_.cycleBudgetMs;
    auto w = [this](Word i) { return words_[i].load(std::memory_order_relaxed); };
    out.stats.runs = w(WRuns);
    out.stats.passes = w(WPasses);
    out.stats.overruns = w(WOverruns);
    out.stats.lastPassMs = w(WLastPass);
    out.stats.longestPassMs = w(WLongest);
    out.stats.reads = w(WReads);
    out.stats.writes = w(WWrites);
    out.stats.writesRefused = w(WRefused);
    out.stats.heapTotal = w(WHeapTotal);
    out.stats.heapUsed = w(WHeapUsed);
    out.stats.heapUsedPeak = w(WHeapPeak);
    out.stats.last = static_cast<Result>(w(WLast));
    getChars(out.lastError, sizeof out.lastError, error_);
}

// Only from this thread.
void xMpThread::publish() {
    const Stats& s = runner_.stats();
    auto put = [this](Word i, uint32_t v) { words_[i].store(v, std::memory_order_relaxed); };
    put(WRuns, s.runs);
    put(WPasses, s.passes);
    put(WOverruns, s.overruns);
    put(WLastPass, s.lastPassMs);
    put(WLongest, s.longestPassMs);
    put(WReads, s.reads);
    put(WWrites, s.writes);
    put(WRefused, s.writesRefused);
    put(WHeapTotal, s.heapTotal);
    put(WHeapUsed, s.heapUsed);
    put(WHeapPeak, s.heapUsedPeak);
    put(WLast, static_cast<uint32_t>(s.last));
}

void xMpThread::entry(void* arg) {
    volatile uint8_t top = 0;       // the stack's top, near enough: this frame
    static_cast<xMpThread*>(arg)->loop(const_cast<uint8_t*>(&top));
}

void xMpThread::loop(void* stackTop) {
    for (;;) {
        const uint32_t f = osThreadFlagsWait(kStart, osFlagsWaitAny, ticks(cfg_.idleCheckMs));
        if ((f & osFlagsError) == 0 && (f & kStart) != 0 && state_.load() != u(State::Idle)) {
            runOne(stackTop);
        }
        idleCheckIn();
    }
}

void xMpThread::idleCheckIn() {
    if (app_.onCycle != nullptr) app_.onCycle(app_.ctx);
}

void xMpThread::runOne(void* stackTop) {
    osThreadFlagsClear(kWake);      // a wake left from the last run's stop
    startedMs_.store(now(), std::memory_order_relaxed);
    uint32_t bytes = 0;
    const iProgramStore::Result o = cfg_.store->openRead(name_, bytes);
    Result r = Result::BadProgram;
    bool notFound = false;
    if (o != iProgramStore::Result::Ok) {
        notFound = true;
        putChars(error_, sizeof error_ / sizeof error_[0],
                 o == iProgramStore::Result::NotFound ? "no such program" : idisplay::iPrograms::resultText(o));
    } else {
        fileOpen_ = true;
        fileBytes_ = bytes;
        fileRead_ = 0;
        uint8_t running = u(State::Starting);
        state_.compare_exchange_strong(running, u(State::Running));   // or it's Stopping already
        Source src;
        src.ctx = this;
        src.read = readFn;
        const size_t limit = cfg_.stackBytes - kStackMargin;
        r = runner_.run(src, cfg_.heap, cfg_.heapBytes, stackTop, limit);
        if (fileOpen_) { cfg_.store->closeRead(); fileOpen_ = false; }
        // The last line of the traceback (the exception itself).
        const char* e = runner_.lastError();
        size_t n = strlen(e);
        while (n > 0 && (e[n - 1] == '\n' || e[n - 1] == '\r')) --n;
        size_t b = n;
        while (b > 0 && e[b - 1] != '\n') --b;
        char line[sizeof(RunnerStatus::lastError)];
        size_t len = n - b < sizeof line - 1 ? n - b : sizeof line - 1;
        memcpy(line, e + b, len);
        line[len] = 0;
        putChars(error_, sizeof error_ / sizeof error_[0], line);
    }
    publish();
    endedMs_.store(now(), std::memory_order_relaxed);
    last_.store(static_cast<uint8_t>(r));
    notFound_.store(notFound);
    ranBefore_.store(true);
    stopReq_.store(false);
    if (cfg_.onEnd != nullptr) cfg_.onEnd(app_.ctx, name_, r, notFound);
    state_.store(u(State::Idle));
}

int xMpThread::readFn(void* ctx, uint8_t* buf, size_t cap) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    // The runner says it runs by now: a stop asked before it did is passed on.
    if (t->stopReq_.load()) t->runner_.requestStop();
    if (!t->fileOpen_) return 0;
    const int n = t->cfg_.store->read(buf, cap);
    if (n > 0) t->fileRead_ += uint32_t(n);
    // Closed as soon as the last byte is in, so the file can be replaced
    // while the program runs.
    if (n < 0 || n == 0 || t->fileRead_ >= t->fileBytes_) {
        t->cfg_.store->closeRead();
        t->fileOpen_ = false;
    }
    return n;
}

uint32_t xMpThread::now() const {
    if (app_.nowMs != nullptr) return app_.nowMs(app_.ctx);
    const uint32_t f = osKernelGetTickFreq();
    const uint32_t t = osKernelGetTickCount();
    return f == 1000u || f == 0 ? t : uint32_t(uint64_t(t) * 1000u / f);
}

uint32_t xMpThread::ticks(uint32_t ms) {
    if (ms == 0) return 0;
    const uint32_t f = osKernelGetTickFreq();
    if (f == 1000u || f == 0) return ms;
    const uint64_t t = (uint64_t(ms) * f + 999u) / 1000u;
    return t > 0xFFFFFFF0u ? 0xFFFFFFF0u : uint32_t(t);
}

uint32_t xMpThread::nowFn(void* ctx) { return static_cast<xMpThread*>(ctx)->now(); }

void xMpThread::sleepFn(void* ctx, uint32_t ms) {
    (void)ctx;
    if (ms == 0) { osThreadYield(); return; }
    osThreadFlagsWait(kWake, osFlagsWaitAny, ticks(ms));
}

void xMpThread::wakeFn(void* ctx) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    if (t->thread_ != nullptr) osThreadFlagsSet(t->thread_, kWake);
}

void xMpThread::printFn(void* ctx, const char* s, size_t n) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    t->app_.print(t->app_.ctx, s, n);
}

void xMpThread::writeFn(void* ctx, const char* name, const idisplay::xTagValue& v, bool ok) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    t->app_.onWrite(t->app_.ctx, name, v, ok);
}

void xMpThread::cycleFn(void* ctx) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    t->publish();
    if (t->app_.onCycle != nullptr) t->app_.onCycle(t->app_.ctx);
}

void xMpThread::fatalFn(void* ctx, const char* what) {
    xMpThread* t = static_cast<xMpThread*>(ctx);
    t->app_.fatal(t->app_.ctx, what);
    for (;;) {
    }
}

}  // namespace upy
