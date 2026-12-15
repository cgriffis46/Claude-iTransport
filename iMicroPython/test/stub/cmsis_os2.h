// A stand-in for CMSIS-RTOS2 on the PC for upy_thread_test: std::threads,
// per-thread flags, a real-time tick at simcmsis::tickFreq (1000 by default;
// 32768 checks the ms-to-tick sums). Only what xMpThread calls.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

typedef void* osThreadId_t;
typedef void (*osThreadFunc_t)(void*);
typedef enum { osPriorityNormal = 24, osPriorityBelowNormal = 16 } osPriority_t;
typedef struct {
    const char* name;
    uint32_t attr_bits;
    void* cb_mem;
    uint32_t cb_size;
    void* stack_mem;
    uint32_t stack_size;
    osPriority_t priority;
    uint32_t tz_module;
    uint32_t reserved;
} osThreadAttr_t;
#define osWaitForever 0xFFFFFFFFu
#define osFlagsWaitAny 0x00000000u
#define osFlagsError 0x80000000u
#define osFlagsErrorTimeout 0xFFFFFFFEu

namespace simcmsis {
inline std::atomic<uint32_t>& tickFreq() { static std::atomic<uint32_t> f{1000}; return f; }
inline std::atomic<int>& threadsMade() { static std::atomic<int> n{0}; return n; }
inline std::atomic<bool>& refuseThreads() { static std::atomic<bool> r{false}; return r; }
struct Thread {
    std::mutex m;
    std::condition_variable cv;
    uint32_t flags = 0;
};
inline thread_local Thread* self = nullptr;
inline uint64_t nowUs() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return (uint64_t)duration_cast<microseconds>(steady_clock::now() - t0).count();
}
}  // namespace simcmsis

inline osThreadId_t osThreadNew(osThreadFunc_t fn, void* arg, const osThreadAttr_t*) {
    if (simcmsis::refuseThreads()) return nullptr;
    simcmsis::Thread* t = new simcmsis::Thread();   // lives for ever, as the thread does
    ++simcmsis::threadsMade();
    std::thread([t, fn, arg] { simcmsis::self = t; fn(arg); }).detach();
    return t;
}
inline uint32_t osThreadFlagsSet(osThreadId_t id, uint32_t f) {
    simcmsis::Thread* t = static_cast<simcmsis::Thread*>(id);
    std::lock_guard<std::mutex> lk(t->m);
    t->flags |= f;
    t->cv.notify_all();
    return t->flags;
}
inline uint32_t osThreadFlagsClear(uint32_t f) {
    simcmsis::Thread* t = simcmsis::self;
    std::lock_guard<std::mutex> lk(t->m);
    const uint32_t was = t->flags;
    t->flags &= ~f;
    return was;
}
inline uint32_t osKernelGetTickFreq() { return simcmsis::tickFreq(); }
inline uint32_t osKernelGetTickCount() {
    return (uint32_t)(simcmsis::nowUs() * simcmsis::tickFreq() / 1000000u);
}
inline uint32_t osThreadFlagsWait(uint32_t f, uint32_t, uint32_t ticks) {
    simcmsis::Thread* t = simcmsis::self;
    std::unique_lock<std::mutex> lk(t->m);
    const auto pred = [t, f] { return (t->flags & f) != 0; };
    if (ticks == osWaitForever) {
        t->cv.wait(lk, pred);
    } else {
        const uint64_t us = (uint64_t)ticks * 1000000u / simcmsis::tickFreq();
        if (!t->cv.wait_for(lk, std::chrono::microseconds(us), pred)) return osFlagsErrorTimeout;
    }
    const uint32_t got = t->flags & f;
    t->flags &= ~got;
    return got;
}
inline int osThreadYield() { std::this_thread::yield(); return 0; }
