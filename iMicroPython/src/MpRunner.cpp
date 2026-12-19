#include "MpRunner.h"
#include <string.h>
#include "upy_host.h"
#include "upy_re.h"
#include "upy_vm.h"

namespace upy {

namespace {
std::atomic<Runner*> g_active{nullptr};

// "text <n>" pieces without printf.
size_t putNum(char* out, size_t at, size_t cap, uint32_t v) {
    char tmp[10];
    size_t n = 0;
    do { tmp[n++] = char('0' + v % 10); v /= 10; } while (v != 0);
    while (n > 0 && at + 1 < cap) out[at++] = tmp[--n];
    return at;
}
size_t putStr(char* out, size_t at, size_t cap, const char* s) {
    while (*s != 0 && at + 1 < cap) out[at++] = *s++;
    return at;
}
} // namespace

const char* resultName(Result r) {
    switch (r) {
        case Result::Done: return "done";
        case Result::Stopped: return "stopped";
        case Result::Error: return "error";
        case Result::NoMemory: return "out of memory";
        case Result::BadProgram: return "not a program this VM loads";
        case Result::Busy: return "busy";
    }
    return "?";
}

Runner* Runner::active() { return g_active.load(); }

Result Runner::run(const uint8_t* mpy, size_t len, void* heap, size_t heapBytes,
                   void* stackTop, size_t stackLimit) {
    return runWith(mpy, len, nullptr, heap, heapBytes, stackTop, stackLimit);
}

Result Runner::run(const Source& src, void* heap, size_t heapBytes, void* stackTop, size_t stackLimit) {
    return runWith(nullptr, 0, &src, heap, heapBytes, stackTop, stackLimit);
}

Result Runner::runWith(const uint8_t* mpy, size_t len, const Source* src, void* heap, size_t heapBytes,
                       void* stackTop, size_t stackLimit) {
    Runner* none = nullptr;
    if (!g_active.compare_exchange_strong(none, this)) return Result::Busy;
    stop_ = false;
    upy_vm_clear_abort();
    errLen_ = 0;
    err_[0] = 0;
    stats_.runs++;
    stats_.passes = 0;
    stats_.overruns = 0;
    stats_.lastPassMs = 0;
    stats_.longestPassMs = 0;
    stats_.heapUsedPeak = 0;
    stats_.heapTotal = 0;
    stats_.heapUsed = 0;
    stats_.reads = 0;
    stats_.writes = 0;
    stats_.writesRefused = 0;
    stats_.codesIn = 0;
    stats_.codesAccepted = 0;
    stats_.codesRefused = 0;
    upy_re_set_max_steps(cfg_.regexMaxSteps);
    overrunsUnlogged_ = 0;
    overrunLogged_ = false;
    sleptMs_ = 0;
    passStart_ = hostNow();
    running_ = true;

    upy_vm_print_t errors = { &Runner::errText, this };
    upy_vm_mem_t mem = {};
    upy_vm_result_t r;
    if (src != nullptr) {
        upy_vm_source_t s = { src->ctx, src->read };
        r = upy_vm_run_source(heap, heapBytes, stackTop, stackLimit, &s, &errors, &mem);
    } else {
        r = upy_vm_run(heap, heapBytes, stackTop, stackLimit, mpy, len, &errors, &mem);
    }

    running_ = false;
    stats_.heapTotal = uint32_t(mem.total);
    stats_.heapUsed = uint32_t(mem.used);
    if (stats_.heapUsed > stats_.heapUsedPeak) stats_.heapUsedPeak = stats_.heapUsed;
    if (overrunsUnlogged_ != 0) logOverrun(0, hostNow());
    g_active.store(nullptr);

    Result res = Result::Error;
    switch (r) {
        case UPY_VM_DONE: res = Result::Done; break;
        case UPY_VM_STOPPED: res = Result::Stopped; break;
        case UPY_VM_ERROR: res = Result::Error; break;
        case UPY_VM_NO_MEMORY: res = Result::NoMemory; break;
        case UPY_VM_BAD_PROGRAM: res = Result::BadProgram; break;
    }
    stats_.last = res;
    return res;
}

void Runner::requestStop() {
    if (!running_) return;
    stop_ = true;
    upy_vm_abort();
    if (cfg_.wake != nullptr) cfg_.wake(cfg_.ctx);
}

void Runner::errText(void* ctx, const char* s, size_t len) {
    Runner* self = static_cast<Runner*>(ctx);
    self->hostPrint(s, len);
    // Keep the tail: the exception's own line is last.
    for (size_t i = 0; i < len; ++i) {
        if (self->errLen_ + 1 >= kErrBytes) {
            memmove(self->err_, self->err_ + 64, self->errLen_ - 64);
            self->errLen_ -= 64;
        }
        self->err_[self->errLen_++] = s[i];
    }
    self->err_[self->errLen_] = 0;
}

int32_t Runner::hostFind(const char* name) {
    return cfg_.tags != nullptr ? cfg_.tags->find(name) : -1;
}

bool Runner::hostRead(int32_t h, idisplay::xTagValue& out) {
    stats_.reads++;
    return cfg_.tags != nullptr && cfg_.tags->read(h, out);
}

bool Runner::hostWrite(int32_t h, const char* name, const idisplay::xTagValue& v) {
    bool ok = cfg_.tags != nullptr && cfg_.tags->write(h, v);
    stats_.writes++;
    if (!ok) stats_.writesRefused++;
    if (cfg_.onWrite != nullptr) cfg_.onWrite(cfg_.ctx, name, v, ok);
    return ok;
}

void Runner::logOverrun(uint32_t passMs, uint32_t now) {
    char line[96];
    size_t n = 0;
    if (passMs != 0) {
        n = putStr(line, n, sizeof line, "[upy] pass ");
        n = putNum(line, n, sizeof line, passMs);
        n = putStr(line, n, sizeof line, " ms, over the budget of ");
        n = putNum(line, n, sizeof line, cfg_.cycleBudgetMs);
        n = putStr(line, n, sizeof line, " ms");
        if (overrunsUnlogged_ != 0) {
            n = putStr(line, n, sizeof line, " (and ");
            n = putNum(line, n, sizeof line, overrunsUnlogged_);
            n = putStr(line, n, sizeof line, " more since the last line)");
        }
    } else {
        n = putStr(line, n, sizeof line, "[upy] ");
        n = putNum(line, n, sizeof line, overrunsUnlogged_);
        n = putStr(line, n, sizeof line, " more passes over the budget");
    }
    n = putStr(line, n, sizeof line, "\r\n");
    hostPrint(line, n);
    overrunsUnlogged_ = 0;
    lastOverrunLog_ = now;
    overrunLogged_ = true;
}

void Runner::hostCycle() {
    uint32_t now = hostNow();
    uint32_t wall = now - passStart_;
    uint32_t pass = wall > sleptMs_ ? wall - sleptMs_ : 0;
    passStart_ = now;
    sleptMs_ = 0;
    stats_.passes++;
    stats_.lastPassMs = pass;
    if (pass > stats_.longestPassMs) stats_.longestPassMs = pass;
    if (cfg_.cycleBudgetMs != 0 && pass > cfg_.cycleBudgetMs) {
        stats_.overruns++;
        if (!overrunLogged_ || uint32_t(now - lastOverrunLog_) >= cfg_.overrunLogMs) {
            logOverrun(pass, now);
        } else {
            overrunsUnlogged_++;
        }
    }
    if ((stats_.passes & 31u) == 1u) {
        upy_vm_mem_t mem;
        upy_vm_mem(&mem);
        if (mem.used > stats_.heapUsedPeak) stats_.heapUsedPeak = uint32_t(mem.used);
    }
    if (cfg_.onCycle != nullptr) cfg_.onCycle(cfg_.ctx);
    if (stop_) upy_vm_abort();   // again: one request is enough, whatever ran since
}

void Runner::hostSleep(uint32_t ms) {
    uint32_t start = hostNow();
    if (ms == 0) {
        if (!stop_) cfg_.sleepMs(cfg_.ctx, 0);
    } else {
        while (!stop_) {
            uint32_t elapsed = hostNow() - start;
            if (elapsed >= ms) break;
            uint32_t left = ms - elapsed;
            if (cfg_.wake == nullptr && left > cfg_.sliceMs) left = cfg_.sliceMs;
            cfg_.sleepMs(cfg_.ctx, left);
        }
    }
    sleptMs_ += hostNow() - start;
    if (stop_) upy_vm_abort();
}

int Runner::hostCodeNext(uint32_t timeoutMs, bool forever, Code& out) {
    if (cfg_.codes == nullptr) return -1;
    uint32_t start = hostNow();
    int got = 0;
    // In slices, so a stop is seen; the time waiting isn't the pass's.
    for (;;) {
        if (stop_) break;
        uint32_t elapsed = hostNow() - start;
        uint32_t wait = cfg_.sliceMs;
        if (!forever) {
            if (elapsed >= timeoutMs) {
                if (cfg_.codes->next(out, 0)) got = 1;   // one last look
                break;
            }
            if (timeoutMs - elapsed < wait) wait = timeoutMs - elapsed;
        }
        if (cfg_.codes->next(out, wait)) {
            got = 1;
            break;
        }
    }
    sleptMs_ += hostNow() - start;
    if (stop_) upy_vm_abort();
    if (got) stats_.codesIn++;
    return got;
}

bool Runner::hostCodeAccept(uint32_t token, const char* label) {
    bool ok = cfg_.codes != nullptr && cfg_.codes->accept(token, label);
    if (ok) {
        stats_.codesAccepted++;
    } else {
        stats_.codesRefused++;
    }
    return ok;
}

void Runner::hostPrint(const char* s, size_t len) {
    if (cfg_.print != nullptr) cfg_.print(cfg_.ctx, s, len);
}

void Runner::hostFatal(const char* what) {
    running_ = false;
    if (cfg_.fatal != nullptr) cfg_.fatal(cfg_.ctx, what);
    for (;;) {
        // fatal must not return; nothing safe is left to do (the watchdog).
    }
}

} // namespace upy

// --- the C side's calls ----------------------------------------------------

using upy::Runner;

extern "C" int32_t upy_host_find(const char* name) {
    Runner* r = Runner::active();
    return r != nullptr ? r->hostFind(name) : -1;
}

extern "C" bool upy_host_read(int32_t handle, upy_tag_value_t* out) {
    Runner* r = Runner::active();
    idisplay::xTagValue v;
    if (r == nullptr || !r->hostRead(handle, v)) return false;
    out->kind = v.kind == idisplay::xTagValue::Kind::Bool ? UPY_TAG_BOOL
              : v.kind == idisplay::xTagValue::Kind::Number ? UPY_TAG_NUMBER : UPY_TAG_NONE;
    out->b = v.b;
    out->number = v.number;
    return true;
}

extern "C" bool upy_host_write(int32_t handle, const char* name, const upy_tag_value_t* value) {
    Runner* r = Runner::active();
    if (r == nullptr) return false;
    idisplay::xTagValue v = value->kind == UPY_TAG_BOOL ? idisplay::xTagValue::boolean(value->b)
                          : idisplay::xTagValue::num(value->number);
    return r->hostWrite(handle, name, v);
}

extern "C" uint32_t upy_host_now_ms(void) {
    Runner* r = Runner::active();
    return r != nullptr ? r->hostNow() : 0;
}

extern "C" void upy_host_sleep_ms(uint32_t ms) {
    if (Runner* r = Runner::active()) r->hostSleep(ms);
}

extern "C" void upy_host_cycle(void) {
    if (Runner* r = Runner::active()) r->hostCycle();
}

extern "C" void upy_host_print(const char* s, size_t len) {
    if (Runner* r = Runner::active()) r->hostPrint(s, len);
}

extern "C" void upy_host_fatal(const char* what) {
    if (Runner* r = Runner::active()) r->hostFatal(what);
    for (;;) {
    }
}

extern "C" int upy_host_code_next(uint32_t timeout_ms, bool forever, upy_code_t* out) {
    Runner* r = Runner::active();
    if (r == nullptr) return -1;
    upy::Code c;
    int got = r->hostCodeNext(timeout_ms, forever, c);
    if (got == 1) {
        out->token = c.token;
        out->seq = c.seq;
        out->trigger = c.trigger;
        out->t_ms = c.tMs;
        out->utc_ms = c.utcMs;
        out->format = c.format != nullptr ? c.format : "";
        out->text = c.text != nullptr ? c.text : "";
        out->len = c.text != nullptr ? c.len : 0;
        out->truncated = c.truncated;
    }
    return got;
}

extern "C" bool upy_host_code_accept(uint32_t token, const char* label, size_t label_len) {
    Runner* r = Runner::active();
    if (r == nullptr) return false;
    char buf[UPY_CODE_LABEL_MAX + 1];
    if (label_len > UPY_CODE_LABEL_MAX) label_len = UPY_CODE_LABEL_MAX;
    memcpy(buf, label, label_len);
    buf[label_len] = 0;
    return r->hostCodeAccept(token, buf);
}
