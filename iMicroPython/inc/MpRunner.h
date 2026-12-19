// upy::Runner: a user's precompiled program (.mpy) run by MicroPython in one
// RTOS thread, the PLC reached through the `plc` module (modules/plc).
//
// The thread is the application's (hw/freertos/xMpThread, or a test's): it
// calls run() with the program, a heap and its own stack's top, and run()
// returns when the program ends. No scan cycle: the program loops by itself,
// calls plc.cycle() at the end of each pass and plc.sleep_ms() to give the
// CPU back. A pass longer than cycleBudgetMs (wall time from one cycle() to
// the next, less the time in plc.sleep_ms(), so preemption by other threads
// counts) is logged and counted; the program carries on. A pass that never
// ends is the watchdog's business (onCycle is the check-in).
//
// MicroPython keeps its state in globals: one Runner runs at a time.
//
// Not safety: a program's writes go through the iTagSource it is given (an
// allow-listed view is the application's to give) and each is audited by
// onWrite. Nothing that keeps a person safe may depend on a Python program.
#pragma once
#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include "iCodeSource.h"
#include "iTagSource.h"

namespace upy {

enum class Result : uint8_t {
    Done,        // the program ended (or called sys.exit())
    Stopped,     // requestStop()
    Error,       // an exception it didn't catch (lastError())
    NoMemory,    // MemoryError it didn't catch
    BadProgram,  // not a .mpy this VM loads (another mpy-cross version?)
    Busy,        // a program is already running
};

const char* resultName(Result r);

// A program read while it loads (a file): read() fills buf with up to cap
// bytes and returns how many, 0 at the end, negative when the store fails.
// Called from the program's thread, only until the program starts.
struct Source {
    void* ctx = nullptr;
    int (*read)(void* ctx, uint8_t* buf, size_t cap) = nullptr;
};

struct Config {
    // The program's tags: a view of its own (it is called from the program's
    // thread, not the GUI's). nullptr: plc.Tag() finds nothing.
    idisplay::iTagSource* tags = nullptr;
    void* ctx = nullptr;                                       // given to every hook
    uint32_t (*nowMs)(void* ctx) = nullptr;                    // required
    // The thread's sleep (osDelay or a flag wait with a timeout), required.
    // With wake, a stop ends it early; without, sleeps go in sliceMs pieces.
    void (*sleepMs)(void* ctx, uint32_t ms) = nullptr;
    void (*wake)(void* ctx) = nullptr;                         // from any thread
    void (*print)(void* ctx, const char* s, size_t len) = nullptr;  // print() and messages
    void (*onWrite)(void* ctx, const char* name, const idisplay::xTagValue& v, bool ok) = nullptr;
    void (*onCycle)(void* ctx) = nullptr;                      // every plc.cycle()
    void (*fatal)(void* ctx, const char* what) = nullptr;      // required; never returns
    // The `barcode` module's codes (a vision node's ScriptFilter). nullptr:
    // barcode.next() raises RuntimeError.
    iCodeSource* codes = nullptr;
    // The steps one regex match may take (re's matcher; upy_re.h) before it
    // raises RuntimeError. 0: UPY_RE_DEFAULT_STEPS (100000).
    uint32_t regexMaxSteps = 0;
    uint32_t cycleBudgetMs = 0;    // 0: passes aren't checked
    uint32_t overrunLogMs = 1000;  // at most one overrun line per this
    uint32_t sliceMs = 20;
};

// Read from other threads as plain 32-bit words (a line may mix two passes).
struct Stats {
    uint32_t runs = 0;
    uint32_t passes = 0;          // plc.cycle() calls, this run
    uint32_t overruns = 0;        // this run
    uint32_t lastPassMs = 0;
    uint32_t longestPassMs = 0;   // this run
    uint32_t reads = 0;           // this run
    uint32_t writes = 0;          // this run
    uint32_t writesRefused = 0;   // this run
    uint32_t codesIn = 0;         // barcode.next() gave a code, this run
    uint32_t codesAccepted = 0;   // barcode.accept() sent one on, this run
    uint32_t codesRefused = 0;    // barcode.accept() that the source refused, this run
    uint32_t heapTotal = 0;       // at the end of the run (0 while it runs)
    uint32_t heapUsed = 0;
    uint32_t heapUsedPeak = 0;    // sampled every 32 passes and at the end
    Result last = Result::Done;
};

class Runner {
public:
    explicit Runner(const Config& cfg) : cfg_(cfg) {}

    // The program's thread: runs one program to its end. stackTop is an
    // address near the top of this thread's stack, stackLimit how much of it
    // the VM may use (the stack's size less 1 KB is MicroPython's choice).
    // The heap is the program's alone while it runs.
    Result run(const uint8_t* mpy, size_t len, void* heap, size_t heapBytes,
               void* stackTop, size_t stackLimit);
    // The same, the program read from a source (a store's file).
    Result run(const Source& src, void* heap, size_t heapBytes, void* stackTop, size_t stackLimit);

    // Any thread: the running program stops at its next branch or plc call,
    // whatever it catches. Ignored when nothing runs.
    void requestStop();

    bool running() const { return running_.load(); }
    const Stats& stats() const { return stats_; }
    // The tail of the last failed run's traceback ("" after a good one).
    const char* lastError() const { return err_; }

    // For the C side (upy_host.cpp's functions): the running program's calls.
    int32_t hostFind(const char* name);
    bool hostRead(int32_t h, idisplay::xTagValue& out);
    bool hostWrite(int32_t h, const char* name, const idisplay::xTagValue& v);
    void hostCycle();
    void hostSleep(uint32_t ms);
    int hostCodeNext(uint32_t timeoutMs, bool forever, Code& out);
    bool hostCodeAccept(uint32_t token, const char* label);
    void hostPrint(const char* s, size_t len);
    [[noreturn]] void hostFatal(const char* what);
    uint32_t hostNow() { return cfg_.nowMs(cfg_.ctx); }
    static Runner* active();

private:
    Result runWith(const uint8_t* mpy, size_t len, const Source* src, void* heap, size_t heapBytes,
                   void* stackTop, size_t stackLimit);
    static void errText(void* ctx, const char* s, size_t len);
    void logOverrun(uint32_t passMs, uint32_t now);

    Config cfg_;
    Stats stats_;
    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    uint32_t passStart_ = 0;
    uint32_t sleptMs_ = 0;        // in plc.sleep_ms() since passStart_
    uint32_t lastOverrunLog_ = 0;
    uint32_t overrunsUnlogged_ = 0;
    bool overrunLogged_ = false;
    static const size_t kErrBytes = 256;
    char err_[kErrBytes] = {};
    size_t errLen_ = 0;
};

} // namespace upy
