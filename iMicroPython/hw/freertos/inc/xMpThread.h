// upy::xMpThread: the RTOS thread user programs run in (CMSIS-RTOS2, so
// FreeRTOS, Zephyr and the ESP32's shim alike). It owns the thread and a
// upy::Runner; the store, the heap and the hooks are the application's.
//
//   static uint8_t upyHeap[48 * 1024];          // CCM on an F405: no DMA there, fine
//   upy::xMpThread::Config c;
//   c.store = &programs;                          // LittleFsProgramStore
//   c.runner.tags = &plcTags;                     // the view a program may use
//   c.runner.print = printToLog; c.runner.fatal = panic; c.runner.cycleBudgetMs = 50;
//   c.heap = upyHeap; c.heapBytes = sizeof upyHeap;
//   static upy::xMpThread upyThread(c);
//   upyThread.begin();
//   upyThread.start("pump");                      // or `prog run pump` at the console
//
// start() and stop() only ask: they return at once, from any thread. The
// thread waits for a start (idleCheckMs at a time, calling onCycle each
// time so a watchdog sees it alive while idle), opens the program, runs it
// to its end and goes back to waiting. Nothing restarts a program by
// itself. The file is read only while the program loads and closed as soon
// as its last byte is in, so a new version can be uploaded while it runs
// (run again to use it).
//
// A stop asked at any moment is kept: before the load (the source's first
// read looks for it), during it, or while it runs (Runner::requestStop()).
//
// Times: nowMs from osKernelGetTickCount() and osKernelGetTickFreq() (give
// runner.nowMs for a tick that isn't a whole number of ms, or the count's
// wrap won't be a ms one); sleeps in ticks, rounded up, woken early by a
// stop (thread flag kWake).
//
// The thread's stack: MicroPython's limit is stackBytes less kStackMargin,
// measured from the thread function's frame. RAM here: 784 bytes (M4) plus
// the stack and the heap.
#pragma once
#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include "cmsis_os2.h"
#include "MpRunner.h"
#include "iProgramRunner.h"
#include "iProgramStore.h"

namespace upy {

class xMpThread : public iProgramRunner {
public:
    static constexpr uint32_t kStart = 0x00000001u;   // thread flags
    static constexpr uint32_t kWake = 0x00000002u;
    static constexpr size_t kStackMargin = 1024;

    struct Config {
        iProgramStore* store = nullptr;     // required
        // The program's hooks and budget: tags, ctx, print, onWrite, onCycle,
        // fatal (required), cycleBudgetMs, overrunLogMs. nowMs is optional;
        // sleepMs and wake are this thread's own (any given are ignored).
        upy::Config runner;
        void* heap = nullptr;               // required: the program's heap
        size_t heapBytes = 0;
        uint32_t stackBytes = 8192;
        void* stackMem = nullptr;           // optional static stack (stackBytes, 8-aligned)
        void* cbMem = nullptr;              // optional static control block
        uint32_t cbSize = 0;
        osPriority_t priority = osPriorityBelowNormal;
        const char* threadName = "upy";
        uint32_t idleCheckMs = 1000;        // onCycle at least this often while idle
        // After each run (or a program that couldn't be opened), from the thread.
        void (*onEnd)(void* ctx, const char* program, Result r, bool notFound) = nullptr;
    };

    explicit xMpThread(const Config& c);

    // Creates the thread. false: no store, heap or fatal hook, or the kernel refused.
    bool begin();

    PResult start(const char* name) override;
    PResult stop() override;
    void status(RunnerStatus& out) const override;

    const Runner& runner() const { return runner_; }
    osThreadId_t thread() const { return thread_; }

private:
    static upy::Config wrap(const upy::Config& app, xMpThread* self);
    static void entry(void* arg);
    void loop(void* stackTop);
    void runOne(void* stackTop);
    static uint32_t nowFn(void* ctx);
    static void sleepFn(void* ctx, uint32_t ms);
    static void wakeFn(void* ctx);
    static void printFn(void* ctx, const char* s, size_t n);
    static void writeFn(void* ctx, const char* name, const idisplay::xTagValue& v, bool ok);
    static void cycleFn(void* ctx);
    static void fatalFn(void* ctx, const char* what);
    static int readFn(void* ctx, uint8_t* buf, size_t cap);
    uint32_t now() const;
    static uint32_t ticks(uint32_t ms);
    void idleCheckIn();

    Config cfg_;
    upy::Config app_;                       // the application's hooks, as given
    Runner runner_;
    osThreadId_t thread_ = nullptr;
    std::atomic<uint8_t> state_{0};         // RunnerStatus::State
    std::atomic<bool> stopReq_{false};
    char name_[idisplay::xProgramInfo::kMaxName + 1] = {};
    // What status() reads from other threads: written by this thread as
    // relaxed atomic words (a status may mix two passes, never tears a word).
    void publish();
    enum Word { WRuns, WPasses, WOverruns, WLastPass, WLongest, WReads, WWrites, WRefused,
                WHeapTotal, WHeapUsed, WHeapPeak, WLast, WWords };
    std::atomic<uint32_t> words_[WWords];
    std::atomic<bool> ranBefore_{false};
    std::atomic<uint8_t> last_{0};
    std::atomic<bool> notFound_{false};
    std::atomic<uint32_t> startedMs_{0};
    std::atomic<uint32_t> endedMs_{0};
    std::atomic<char> error_[sizeof(RunnerStatus::lastError)];
    std::atomic<char> shown_[idisplay::xProgramInfo::kMaxName + 1];   // name_ for status()
    // The open file while it loads.
    uint32_t fileBytes_ = 0;
    uint32_t fileRead_ = 0;
    bool fileOpen_ = false;
};

}  // namespace upy
