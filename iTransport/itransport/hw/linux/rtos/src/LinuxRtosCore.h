// The Linux RTOS layer's insides, shared by LinuxRtos.cpp (FreeRTOS's API)
// and LinuxCmsisOs2.cpp (CMSIS-RTOS2's). Not for applications.
//
// Locks, and the only order they are ever taken in:
//   registry (threads known) -> an object's mutex -> a thread's own mutex.
// Nothing that holds an object's or a thread's mutex takes the registry:
// self(), which may adopt the calling thread into the registry, is always
// called before an object's mutex is taken.
#pragma once

#include <pthread.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include "FreeRTOS.h"
#include "task.h"

// A task (FreeRTOS) and a thread (CMSIS-RTOS2) are the same object.
struct linuxrtos_thread {
    std::mutex m;                  // guards everything below that isn't atomic
    std::condition_variable cv;    // flags, notifications and delays wait on it
    uint32_t flags = 0;            // CMSIS-RTOS2 thread flags
    uint32_t notifyValue = 0;      // FreeRTOS notification, index 0
    bool notifyPending = false;
    std::mutex* waitMu = nullptr;  // the object it is blocked on, if any
    std::condition_variable* waitCv = nullptr;
    std::atomic<bool> kill{false}; // vTaskDelete()/osThreadTerminate() by another thread
    std::atomic<int> state{eReady};
    std::atomic<uint32_t> priority{0};

    TaskFunction_t fn = nullptr;
    void* arg = nullptr;
    bool adopted = false;          // a thread this layer didn't start (main, std::thread)
    bool gated = false;            // created before the kernel started: waits for it
    size_t stackAsked = 0;         // bytes, as the firmware asked
    size_t stackGiven = 0;         // bytes, the pthread's
    std::atomic<uintptr_t> stackLo{0}, stackHi{0};   // known once it runs
    char name[32] = {};
};

// A queue, or (as in FreeRTOS) a semaphore or mutex.
struct QueueDefinition {
    enum Kind { Queue, Binary, Counting, Mutex, Recursive };
    std::mutex m;
    std::condition_variable cv;
    Kind kind = Queue;
    size_t item = 0;     // bytes an item (0 for semaphores)
    size_t length = 0;   // items, or a semaphore's maximum count
    size_t count = 0;    // items waiting, or the count
    size_t head = 0;
    uint8_t* storage = nullptr;
    linuxrtos_thread* owner = nullptr;   // a mutex's holder
    uint32_t depth = 0;                  // a recursive mutex's takes
};

namespace linuxrtos {
namespace detail {

using Clock = std::chrono::steady_clock;

struct Deadline {
    bool forever;
    Clock::time_point at;
};
Deadline deadlineIn(uint32_t ticks);   // portMAX_DELAY / osWaitForever: forever

uint32_t tickNow();

// The calling thread's record; a thread this layer didn't start is adopted
// (registered) on its first call, and forgotten when it ends.
linuxrtos_thread* self();
[[noreturn]] void exitSelf();

// Runs fn(arg) in a new detached pthread. Null if pthread_create() refused.
linuxrtos_thread* createThread(TaskFunction_t fn, void* arg, const char* name, size_t stackBytes,
                               uint32_t priority);
// Calls f(t) with the registry held if t is a live thread; false if not.
template <typename F> bool withThread(linuxrtos_thread* t, F f);
// Ends another thread at its next blocking call (sets kill, wakes it).
bool terminate(linuxrtos_thread* t);
size_t stackUnusedBytes(linuxrtos_thread* t);
uint32_t threadCount();

std::mutex& registryMutex();
bool isLive(linuxrtos_thread* t);   // registry held

template <typename F> bool withThread(linuxrtos_thread* t, F f) {
    std::lock_guard<std::mutex> r(registryMutex());
    if (t == nullptr || !isLive(t)) return false;
    f(t);
    return true;
}

// Blocks on cv (whose mutex `l` holds) until pred(), the deadline, or the
// thread is told to end (then it ends here). `me` is self(), taken before
// `l` was locked. Returns pred() as it was when the wait ended.
template <typename Pred>
bool waitOn(linuxrtos_thread* me, std::unique_lock<std::mutex>& l, std::condition_variable& cv,
            const Deadline& d, Pred pred) {
    const bool own = (&cv == &me->cv);   // then l holds me->m already
    if (!own) {
        std::lock_guard<std::mutex> g(me->m);
        me->waitMu = l.mutex();
        me->waitCv = &cv;
    }
    me->state.store(eBlocked, std::memory_order_relaxed);
    auto p = [&] { return me->kill.load() || pred(); };
    bool ok;
    if (d.forever) {
        cv.wait(l, p);
        ok = true;
    } else {
        ok = cv.wait_until(l, d.at, p);
    }
    if (!own) {
        std::lock_guard<std::mutex> g(me->m);
        me->waitMu = nullptr;
        me->waitCv = nullptr;
    }
    me->state.store(eRunning, std::memory_order_relaxed);
    // Ends with `l` still held: the caller's unique_lock (and anything
    // declared after it) unlocks and tidies up as pthread_exit() unwinds.
    if (me->kill.load()) exitSelf();
    return ok && pred();
}

// The kernel's state as CMSIS-RTOS2 counts it: 0 inactive, 1 ready
// (initialised), 2 running.
int kernelState();
bool kernelInitialize();
void kernelStartAndWait();   // opens the gate, then waits for linuxrtos_request_stop()

}  // namespace detail
}  // namespace linuxrtos
