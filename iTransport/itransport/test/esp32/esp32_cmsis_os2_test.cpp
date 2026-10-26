// Host test for EspIdfCmsisOs2.cpp, the CMSIS-RTOS2 shim on ESP-IDF's
// FreeRTOS, run on FreeRTOS's own kernel (V10.5.1, the version ESP-IDF
// v5.3.2 carries) on its POSIX port: real tasks, a real scheduler and
// tick, so blocking, waking, timeouts and priorities are the kernel's,
// not a model's. test/esp32/kernel/ maps ESP-IDF's "freertos/..." include
// path onto the kernel and stands in for ESP-IDF's xPortInIsrContext().
//
// Then EspIdfI2CTransport over the shim with its real worker task: two
// threads sharing a bus and its mutex through FreeRtosTransport, each
// woken by its thread flag when the worker ends its transfer
// (test/esp32/sim/'s i2c_master over simulated chips).
//
// Built by CMake when FREERTOS_KERNEL_DIR is given (a FreeRTOS-Kernel
// checkout: git clone --branch V10.5.1 https://github.com/FreeRTOS/FreeRTOS-Kernel).
// As one line, from test/ (K = that checkout):
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32/kernel -I$K/include -I$K/portable/ThirdParty/GCC/Posix -I$K/portable/ThirdParty/GCC/Posix/utils -Iesp32/sim -I../hw/esp32/inc -I../hw/freertos/inc -I../inc esp32/esp32_cmsis_os2_test.cpp ../hw/esp32/src/EspIdfCmsisOs2.cpp ../hw/esp32/src/EspIdfI2CTransport.cpp ../src/I2CTransport.cpp ../src/BusTransport.cpp ../src/DebugLog.cpp -x c $K/tasks.c $K/queue.c $K/list.c $K/timers.c $K/portable/MemMang/heap_3.c $K/portable/ThirdParty/GCC/Posix/port.c $K/portable/ThirdParty/GCC/Posix/utils/wait_for_event.c -x none -lpthread -o esp32_cmsis_os2_test
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "cmsis_os2.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "EspIdfI2CTransport.h"

static std::atomic<int> g_checks{0}, g_failures{0};
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); std::fflush(stdout); } } while (0)

static osThreadAttr_t attrs(const char* name, osPriority_t prio, uint32_t stack = 0) {
    osThreadAttr_t a;
    std::memset(&a, 0, sizeof a);
    a.name = name;
    a.priority = prio;
    a.stack_size = stack;
    return a;
}

// A finished test thread suspends itself instead of being deleted (CMSIS
// threads may not return here). On FreeRTOS's POSIX port a deleted task's
// pthread is reaped by the idle task, which needs glibc's stack cache lock;
// a task preempted by the tick inside pthread_create() can hold it, and
// then the two wait for each other for ever (seen here, about one run in
// thirty). Not something an ESP32 has.
static void parkForever() {
    for (;;) vTaskSuspend(nullptr);
}

// Runs fn in a thread of its own and waits until it is done.
struct Helper {
    void (*fn)(void*);
    void* arg;
    std::atomic<bool> done{false};
};
static void helperEntry(void* p) {
    Helper* h = static_cast<Helper*>(p);
    h->fn(h->arg);
    h->done = true;
    parkForever();
}
static osThreadId_t spawn(Helper& h, osPriority_t prio = osPriorityNormal) {
    osThreadAttr_t a = attrs("helper", prio);
    return osThreadNew(helperEntry, &h, &a);
}
static void join(Helper& h) {
    for (int i = 0; i < 5000 && !h.done; ++i) osDelay(1);
    CHECK(h.done);
}

// ---- kernel ----------------------------------------------------------------

static void testKernel() {
    CHECK(osKernelGetState() == osKernelRunning);
    CHECK(osKernelStart() == osError);                   // ESP-IDF started it already
    CHECK(osKernelGetTickFreq() == 1000);
    const uint32_t t0 = osKernelGetTickCount();
    CHECK(osDelay(20) == osOK);
    const uint32_t gone = osKernelGetTickCount() - t0;
    CHECK(gone >= 20 && gone < 200);
    CHECK(osDelay(0) == osOK);
    const uint32_t until = osKernelGetTickCount() + 15;
    CHECK(osDelayUntil(until) == osOK && (int32_t)(osKernelGetTickCount() - until) >= 0);
    CHECK(osDelayUntil(osKernelGetTickCount() - 5) == osErrorParameter);   // in the past
    {
        SimIsr isr;
        CHECK(osDelay(1) == osErrorISR);
        CHECK(osKernelStart() == osErrorISR);
        CHECK(osKernelGetTickCount() - t0 >= 20);        // allowed in an interrupt
    }
}

// ---- threads ---------------------------------------------------------------

static std::atomic<int> g_ran{0};
static std::atomic<UBaseType_t> g_prio{0};
static std::atomic<void*> g_argSeen{nullptr};
static void threadBody(void* arg) {
    g_argSeen = arg;
    g_prio = uxTaskPriorityGet(nullptr);
    ++g_ran;
    parkForever();
}

static void testThreads() {
    int token = 0;
    osThreadAttr_t a = attrs("t-normal", osPriorityNormal, 2048);
    osThreadId_t t = osThreadNew(threadBody, &token, &a);
    CHECK(t != nullptr);
    for (int i = 0; i < 100 && g_ran == 0; ++i) osDelay(1);
    CHECK(g_ran == 1 && g_argSeen == &token);
    CHECK(g_prio == 6);                                  // osPriorityNormal (24) / 4
    struct { osPriority_t cmsis; UBaseType_t rtos; } map[] = {
        {osPriorityLow, 2}, {osPriorityBelowNormal, 4}, {osPriorityAboveNormal, 8},
        {osPriorityHigh, 10}, {osPriorityRealtime, 12}, {osPriorityISR, 14},
    };
    for (auto& m : map) {
        const int before = g_ran;
        a = attrs("t-prio", m.cmsis);
        CHECK(osThreadNew(threadBody, nullptr, &a) != nullptr);
        for (int i = 0; i < 100 && g_ran == before; ++i) osDelay(1);
        CHECK(g_ran == before + 1 && g_prio == m.rtos);
    }
    // No attributes: the defaults (normal priority, 4 KB).
    const int before = g_ran;
    CHECK(osThreadNew(threadBody, nullptr, nullptr) != nullptr);
    for (int i = 0; i < 100 && g_ran == before; ++i) osDelay(1);
    CHECK(g_ran == before + 1 && g_prio == 6);
    // Refused: static memory, a bad priority, no function, an interrupt.
    static uint8_t mem[256];
    a = attrs("t-static", osPriorityNormal);
    a.cb_mem = mem;
    CHECK(osThreadNew(threadBody, nullptr, &a) == nullptr);
    a = attrs("t-static", osPriorityNormal);
    a.stack_mem = mem;
    CHECK(osThreadNew(threadBody, nullptr, &a) == nullptr);
    a = attrs("t-bad", osPriorityError);
    CHECK(osThreadNew(threadBody, nullptr, &a) == nullptr);
    CHECK(osThreadNew(nullptr, nullptr, nullptr) == nullptr);
    {
        SimIsr isr;
        CHECK(osThreadNew(threadBody, nullptr, nullptr) == nullptr);
        CHECK(osThreadGetId() == (osThreadId_t)xTaskGetCurrentTaskHandle());   // allowed
    }
    CHECK(osThreadGetId() == (osThreadId_t)xTaskGetCurrentTaskHandle());
    CHECK(osThreadYield() == osOK);
}

// ---- thread flags ----------------------------------------------------------

struct FlagsArgs {
    osThreadId_t target;
    uint32_t     flags;
    uint32_t     delayMs;
    bool         fromIsr;
};
static void setFlagsLater(void* p) {
    FlagsArgs* f = static_cast<FlagsArgs*>(p);
    osDelay(f->delayMs);
    if (f->fromIsr) {
        SimIsr isr;
        osThreadFlagsSet(f->target, f->flags);
    } else {
        osThreadFlagsSet(f->target, f->flags);
    }
}

static void testThreadFlags() {
    const osThreadId_t me = osThreadGetId();
    osThreadFlagsClear(0x7FFFFFFF);
    // Set from another thread while this one waits: woken, flags returned
    // and cleared.
    FlagsArgs fa{me, 0x0001, 20, false};
    Helper h{setFlagsLater, &fa};
    spawn(h);
    uint32_t t0 = osKernelGetTickCount();
    uint32_t r = osThreadFlagsWait(0x0001, osFlagsWaitAny, 1000);
    uint32_t took = osKernelGetTickCount() - t0;
    CHECK(r == 0x0001 && took >= 15 && took < 500);
    CHECK(osThreadFlagsGet() == 0);
    join(h);

    // Bits not waited for stay set for later.
    osThreadFlagsSet(me, 0x0006);
    CHECK(osThreadFlagsWait(0x0002, osFlagsWaitAny, 0) == 0x0006);   // the flags before clearing
    CHECK(osThreadFlagsGet() == 0x0004);
    CHECK(osThreadFlagsClear(0x0004) == 0x0004 && osThreadFlagsGet() == 0);

    // Wait for all: one bit now, the other later.
    osThreadFlagsSet(me, 0x0010);
    FlagsArgs fb{me, 0x0020, 20, false};
    Helper h2{setFlagsLater, &fb};
    spawn(h2);
    t0 = osKernelGetTickCount();
    r = osThreadFlagsWait(0x0030, osFlagsWaitAll, 1000);
    took = osKernelGetTickCount() - t0;
    CHECK(r == 0x0030 && took >= 15);
    CHECK(osThreadFlagsGet() == 0);
    join(h2);

    // No clear.
    osThreadFlagsSet(me, 0x0100);
    CHECK(osThreadFlagsWait(0x0100, osFlagsNoClear, 0) == 0x0100);
    CHECK(osThreadFlagsGet() == 0x0100);
    osThreadFlagsClear(0x0100);

    // Timeouts: none (resource), and a real one.
    CHECK(osThreadFlagsWait(0x0001, osFlagsWaitAny, 0) == osFlagsErrorResource);
    t0 = osKernelGetTickCount();
    CHECK(osThreadFlagsWait(0x0001, osFlagsWaitAny, 30) == osFlagsErrorTimeout);
    took = osKernelGetTickCount() - t0;
    CHECK(took >= 30 && took < 300);
    // A bit not waited for doesn't end the wait early or count.
    FlagsArgs fc{me, 0x0800, 5, false};
    Helper h3{setFlagsLater, &fc};
    spawn(h3);
    t0 = osKernelGetTickCount();
    CHECK(osThreadFlagsWait(0x0001, osFlagsWaitAny, 40) == osFlagsErrorTimeout);
    CHECK(osKernelGetTickCount() - t0 >= 40);
    CHECK(osThreadFlagsGet() == 0x0800);
    osThreadFlagsClear(0x0800);
    join(h3);
    // Waiting for all and failing with only one: CMSIS clears flags only
    // when a wait succeeds, so the one seen is still set afterwards.
    osThreadFlagsSet(me, 0x1000);
    CHECK(osThreadFlagsWait(0x3000, osFlagsWaitAll, 10) == osFlagsErrorTimeout);
    CHECK(osThreadFlagsGet() == 0x1000);
    CHECK(osThreadFlagsWait(0x3000, osFlagsWaitAll, 0) == osFlagsErrorResource);
    CHECK(osThreadFlagsGet() == 0x1000);
    // A bit left set (no notification pending any more) is still found by
    // a wait for it, at once, even with a timeout.
    t0 = osKernelGetTickCount();
    CHECK(osThreadFlagsWait(0x1000, osFlagsWaitAny, 100) == 0x1000);
    CHECK(osKernelGetTickCount() - t0 < 5 && osThreadFlagsGet() == 0);
    osThreadFlagsSet(me, 0x0003);
    CHECK(osThreadFlagsWait(0x0001, osFlagsWaitAny, 0) == 0x0003);
    CHECK(osThreadFlagsWait(0x0002, osFlagsWaitAny, osWaitForever) == 0x0002);

    // From an interrupt.
    FlagsArgs fd{me, 0x0040, 10, true};
    Helper h4{setFlagsLater, &fd};
    spawn(h4);
    CHECK(osThreadFlagsWait(0x0040, osFlagsWaitAny, 1000) == 0x0040);
    join(h4);
    {
        SimIsr isr;
        CHECK(osThreadFlagsSet(me, 0x0002) == 0x0002);   // returns the flags now set
        CHECK(osThreadFlagsWait(0x0002, osFlagsWaitAny, 0) == osFlagsErrorISR);
        CHECK(osThreadFlagsGet() == osFlagsErrorISR);
        CHECK(osThreadFlagsClear(0x0002) == osFlagsErrorISR);
    }
    CHECK(osThreadFlagsClear(0x0002) == 0x0002);
    // Bad arguments.
    CHECK(osThreadFlagsSet(me, 0x80000000u) == osFlagsErrorParameter);
    CHECK(osThreadFlagsSet(nullptr, 1) == osFlagsErrorParameter);
    CHECK(osThreadFlagsWait(0, osFlagsWaitAny, 0) == osFlagsErrorParameter);
    // Index 0 (FreeRTOS's plain notifications, which ESP-IDF uses) is apart.
    xTaskNotifyGive(xTaskGetCurrentTaskHandle());
    CHECK(osThreadFlagsWait(0x0001, osFlagsWaitAny, 10) == osFlagsErrorTimeout);
    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 1);
}

// ---- mutexes ---------------------------------------------------------------

struct MutexArgs {
    osMutexId_t m;
    uint32_t    holdMs;
    std::atomic<bool> holding{false};
    osStatus_t  releaseByOther = osOK;
};
static void holdMutex(void* p) {
    MutexArgs* a = static_cast<MutexArgs*>(p);
    CHECK(osMutexAcquire(a->m, osWaitForever) == osOK);
    a->holding = true;
    osDelay(a->holdMs);
    a->holding = false;
    CHECK(osMutexRelease(a->m) == osOK);
}
static void releaseNotMine(void* p) {
    MutexArgs* a = static_cast<MutexArgs*>(p);
    a->releaseByOther = osMutexRelease(a->m);
}

static void testMutexes() {
    osMutexId_t m = osMutexNew(nullptr);
    CHECK(m != nullptr);
    CHECK(osMutexAcquire(m, 0) == osOK);
    CHECK(osMutexAcquire(m, 0) == osErrorResource);      // not recursive
    CHECK(osMutexRelease(m) == osOK);
    CHECK(osMutexRelease(m) == osErrorResource);         // not held
    // Another thread holds it: a wait that ends when it is given back, a
    // timeout, and no wait at all.
    MutexArgs a;
    a.m = m;
    a.holdMs = 40;
    Helper h{holdMutex, &a};
    spawn(h, osPriorityAboveNormal);
    for (int i = 0; i < 100 && !a.holding; ++i) osDelay(1);
    CHECK(a.holding);
    CHECK(osMutexAcquire(m, 0) == osErrorResource);
    uint32_t t0 = osKernelGetTickCount();
    CHECK(osMutexAcquire(m, 5) == osErrorTimeout);
    CHECK(osKernelGetTickCount() - t0 >= 5);
    CHECK(osMutexAcquire(m, osWaitForever) == osOK);
    CHECK(!a.holding);
    join(h);
    // Released by a thread that doesn't hold it: refused.
    Helper h2{releaseNotMine, &a};
    spawn(h2);
    join(h2);
    CHECK(a.releaseByOther == osErrorResource);
    CHECK(osMutexRelease(m) == osOK);
    // Recursive.
    osMutexAttr_t ra;
    std::memset(&ra, 0, sizeof ra);
    ra.attr_bits = osMutexRecursive | osMutexPrioInherit;
    osMutexId_t r = osMutexNew(&ra);
    CHECK(r != nullptr && r != m);
    CHECK(osMutexAcquire(r, 0) == osOK && osMutexAcquire(r, 0) == osOK);
    CHECK(osMutexRelease(r) == osOK && osMutexRelease(r) == osOK);
    CHECK(osMutexRelease(r) == osErrorResource);
    // Interrupts, null, static memory.
    {
        SimIsr isr;
        CHECK(osMutexAcquire(m, 0) == osErrorISR);
        CHECK(osMutexRelease(m) == osErrorISR);
        CHECK(osMutexNew(nullptr) == nullptr);
    }
    CHECK(osMutexAcquire(nullptr, 0) == osErrorParameter);
    static uint8_t mem[128];
    std::memset(&ra, 0, sizeof ra);
    ra.cb_mem = mem;
    CHECK(osMutexNew(&ra) == nullptr);
    CHECK(osMutexDelete(m) == osOK && osMutexDelete(r) == osOK);
}

// ---- message queues --------------------------------------------------------

struct QueueArgs {
    osMessageQueueId_t q;
    uint32_t           delayMs;
    uint32_t           value;
    bool               fromIsr;
};
static void putLater(void* p) {
    QueueArgs* a = static_cast<QueueArgs*>(p);
    osDelay(a->delayMs);
    if (a->fromIsr) {
        SimIsr isr;
        CHECK(osMessageQueuePut(a->q, &a->value, 0, 0) == osOK);
    } else {
        CHECK(osMessageQueuePut(a->q, &a->value, 0, osWaitForever) == osOK);
    }
}

static void testQueues() {
    osMessageQueueId_t q = osMessageQueueNew(2, sizeof(uint32_t), nullptr);
    CHECK(q != nullptr);
    CHECK(osMessageQueueGetCount(q) == 0 && osMessageQueueGetSpace(q) == 2);
    uint32_t a = 11, b = 22, c = 33, got = 0;
    uint8_t prio = 9;
    CHECK(osMessageQueuePut(q, &a, 0, 0) == osOK && osMessageQueuePut(q, &b, 0, 0) == osOK);
    CHECK(osMessageQueuePut(q, &c, 0, 0) == osErrorResource);   // full
    CHECK(osMessageQueuePut(q, &c, 0, 5) == osErrorTimeout);
    CHECK(osMessageQueueGetCount(q) == 2 && osMessageQueueGetSpace(q) == 0);
    CHECK(osMessageQueueGet(q, &got, &prio, 0) == osOK && got == 11 && prio == 0);   // FIFO
    CHECK(osMessageQueueGet(q, &got, nullptr, 0) == osOK && got == 22);
    CHECK(osMessageQueueGet(q, &got, nullptr, 0) == osErrorResource);
    uint32_t t0 = osKernelGetTickCount();
    CHECK(osMessageQueueGet(q, &got, nullptr, 10) == osErrorTimeout);
    CHECK(osKernelGetTickCount() - t0 >= 10);
    // A put from another thread, and from an interrupt, wakes a get.
    QueueArgs qa{q, 10, 44, false};
    Helper h{putLater, &qa};
    spawn(h);
    CHECK(osMessageQueueGet(q, &got, nullptr, 1000) == osOK && got == 44);
    join(h);
    QueueArgs qb{q, 10, 55, true};
    Helper h2{putLater, &qb};
    spawn(h2);
    CHECK(osMessageQueueGet(q, &got, nullptr, 1000) == osOK && got == 55);
    join(h2);
    {
        SimIsr isr;
        CHECK(osMessageQueuePut(q, &a, 0, 10) == osErrorParameter);   // no waiting in an interrupt
        CHECK(osMessageQueuePut(q, &a, 0, 0) == osOK);
        CHECK(osMessageQueueGetCount(q) == 1);
        CHECK(osMessageQueueGet(q, &got, nullptr, 0) == osOK && got == 11);
        CHECK(osMessageQueueGet(q, &got, nullptr, 0) == osErrorResource);
        CHECK(osMessageQueueNew(1, 4, nullptr) == nullptr);
    }
    CHECK(osMessageQueueNew(0, 4, nullptr) == nullptr && osMessageQueueNew(4, 0, nullptr) == nullptr);
    CHECK(osMessageQueuePut(nullptr, &a, 0, 0) == osErrorParameter);
    CHECK(osMessageQueueDelete(q) == osOK);
}

// ---- timers ----------------------------------------------------------------

static std::atomic<int> g_fired{0};
static std::atomic<void*> g_timerArg{nullptr};
static void onTimer(void* arg) {
    g_timerArg = arg;
    ++g_fired;
}

static void testTimers() {
    int token = 0;
    osTimerId_t t = osTimerNew(onTimer, osTimerPeriodic, &token, nullptr);
    CHECK(t != nullptr);
    CHECK(osTimerIsRunning(t) == 0);
    CHECK(osTimerStop(t) == osErrorResource);            // not running
    CHECK(osTimerStart(t, 0) == osErrorParameter);
    g_fired = 0;
    CHECK(osTimerStart(t, 10) == osOK);
    osDelay(5);
    CHECK(osTimerIsRunning(t) == 1);
    osDelay(100);
    const int n = g_fired;
    CHECK(n >= 8 && n <= 12);                            // every 10 ms for ~105 ms
    CHECK(g_timerArg == &token);
    // A new period restarts it.
    CHECK(osTimerStart(t, 50) == osOK);
    g_fired = 0;
    osDelay(120);
    CHECK(g_fired >= 2 && g_fired <= 3);
    CHECK(osTimerStop(t) == osOK);
    osDelay(5);
    const int stopped = g_fired;
    osDelay(120);
    CHECK(g_fired == stopped && osTimerIsRunning(t) == 0);
    CHECK(osTimerDelete(t) == osOK);
    // One shot.
    osTimerId_t once = osTimerNew(onTimer, osTimerOnce, nullptr, nullptr);
    g_fired = 0;
    CHECK(osTimerStart(once, 10) == osOK);
    osDelay(80);
    CHECK(g_fired == 1 && osTimerIsRunning(once) == 0);
    CHECK(osTimerDelete(once) == osOK);
    // Refused.
    CHECK(osTimerNew(nullptr, osTimerOnce, nullptr, nullptr) == nullptr);
    {
        SimIsr isr;
        CHECK(osTimerNew(onTimer, osTimerOnce, nullptr, nullptr) == nullptr);
    }
}

// ---- EspIdfI2CTransport on the shim ---------------------------------------

struct I2cUser {
    EspIdfI2CTransport* t;
    uint8_t             expect;
    int                 rounds;
    std::atomic<int>    good{0};
};
static void i2cUserBody(void* p) {
    I2cUser* u = static_cast<I2cUser*>(p);
    for (int i = 0; i < u->rounds; ++i) {
        uint8_t v[3] = {0, 0, 0};
        // As a driver does: issue (retry while another holds the bus),
        // then wait for it to land, sleeping on the thread flag.
        while (!u->t->readRegs(0x10, v, 3)) osDelay(1);
        int spins = 0;
        while (u->t->isBusy() && spins < 100) ++spins;
        if (!u->t->isBusy() && !u->t->lastOpFailed() && v[0] == u->expect && v[1] == u->expect + 1 &&
            v[2] == u->expect + 2) {
            ++u->good;
        }
        const uint8_t w[2] = {static_cast<uint8_t>(i), u->expect};
        while (!u->t->writeRegs(0x40, w, 2)) osDelay(1);
        while (u->t->isBusy()) {}
    }
}

static void testI2cOnShim() {
    simI2c().reset();
    for (uint8_t a : {uint8_t(0x44), uint8_t(0x77)}) {
        SimI2cChip& c = simI2c().chips[a];
        c.reg[0x10] = a;
        c.reg[0x11] = a + 1;
        c.reg[0x12] = a + 2;
    }
    EspIdfI2CBus::Config cfg;
    cfg.sdaPin = 8;
    cfg.sclPin = 9;
    cfg.taskStackBytes = 16384;
    static EspIdfI2CBus bus(cfg);
    CHECK(bus.begin() == ESP_OK);
    osMutexId_t m = osMutexNew(nullptr);
    static EspIdfI2CTransport a(&bus, 0x44, m), b(&bus, 0x77, m);
    I2cUser ua{&a, 0x44, 200}, ub{&b, 0x77, 200};
    Helper ha{i2cUserBody, &ua}, hb{i2cUserBody, &ub};
    spawn(ha, osPriorityNormal);
    spawn(hb, osPriorityBelowNormal);
    join(ha);
    join(hb);
    CHECK(ua.good == 200 && ub.good == 200);
    CHECK(bus.failures() == 0);
    CHECK(simI2c().chips[0x44].reg[0x41] == 0x44 && simI2c().chips[0x77].reg[0x41] == 0x77);
    CHECK(simI2c().transfers == 800 && simI2c().devs.size() == 2);
    // And an absent device fails, waking its thread all the same.
    EspIdfI2CTransport none(&bus, 0x50, m);
    uint8_t v = 0;
    CHECK(none.readRegs(0x00, &v, 1));
    while (none.isBusy()) {}
    CHECK(none.lastOpFailed() && bus.failures() == 1);
    CHECK(osMutexAcquire(m, 0) == osOK && osMutexRelease(m) == osOK);   // given back
}

static void runAll(void*) {
    testKernel();
    testThreads();
    testThreadFlags();
    testMutexes();
    testQueues();
    testTimers();
    testI2cOnShim();
    std::printf("esp32_cmsis_os2_test: %d checks, %d failures\n", g_checks.load(), g_failures.load());
    std::fflush(stdout);
    std::exit(g_failures == 0 ? 0 : 1);
}

int main() {
    xTaskCreate(runAll, "test", 16384, nullptr, 6, nullptr);   // osPriorityNormal's level
    vTaskStartScheduler();
    return 1;
}
