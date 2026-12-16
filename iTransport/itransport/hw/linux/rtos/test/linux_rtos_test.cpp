// Tests of the Linux RTOS layer (hw/linux/rtos): FreeRTOS's and
// CMSIS-RTOS2's calls with the rules the MCUs' kernels follow, on real
// threads. Run it under ThreadSanitizer too (the CMake target
// linux_rtos_tsan_test does).
//
//   g++ -std=gnu++17 -O1 -g -Ihw/linux/rtos/inc hw/linux/rtos/test/linux_rtos_test.cpp hw/linux/rtos/src/LinuxRtos.cpp hw/linux/rtos/src/LinuxCmsisOs2.cpp -lpthread -o linux_rtos_test
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "FreeRTOS.h"
#include "LinuxRtos.h"
#include "cmsis_os2.h"
#include "event_groups.h"
#include "message_buffer.h"
#include "queue.h"
#include "semphr.h"
#include "stream_buffer.h"
#include "task.h"

static std::atomic<int> g_checks{0}, g_failures{0};   // CHECK runs on several threads
#define CHECK(c)                                                              \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(c)) {                                                           \
            ++g_failures;                                                     \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                     \
    } while (0)

static uint32_t ms() { return xTaskGetTickCount(); }

// Waits (politely) for a condition another thread makes true.
template <typename F> static bool eventually(F f, uint32_t limitMs = 2000) {
    const uint32_t t0 = ms();
    while (!f()) {
        if (ms() - t0 > limitMs) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

// ---- the kernel's start: threads made after osKernelInitialize() wait ---------

static std::atomic<int> g_gatedRan{0};
static void gatedThread(void*) {
    g_gatedRan = 1;
    osThreadExit();
}

static std::thread g_kernel;
static void testKernelGate() {
    CHECK(osKernelGetState() == osKernelInactive);
    CHECK(osKernelStart() == osError);   // not initialised
    CHECK(osKernelInitialize() == osOK);
    CHECK(osKernelInitialize() == osError);
    CHECK(osKernelGetState() == osKernelReady);
    CHECK(osThreadNew(gatedThread, nullptr, nullptr) != nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(g_gatedRan == 0);   // not before the start
    g_kernel = std::thread([] { CHECK(osKernelStart() == osOK); });
    CHECK(eventually([] { return g_gatedRan == 1; }));
    CHECK(osKernelGetState() == osKernelRunning);
}

// ---- ticks and delays -----------------------------------------------------------

static void testTicks() {
    CHECK(osKernelGetTickFreq() == 1000);
    CHECK(pdMS_TO_TICKS(250) == 250);
    const uint32_t t0 = ms();
    vTaskDelay(30);
    const uint32_t d = ms() - t0;
    CHECK(d >= 30 && d < 200);
    CHECK(osDelayUntil(ms()) == osErrorParameter);       // now
    CHECK(osDelayUntil(ms() - 5) == osErrorParameter);   // past
    const uint32_t target = ms() + 20;
    CHECK(osDelayUntil(target) == osOK);
    CHECK(static_cast<int32_t>(ms() - target) >= 0);

    // Across the 32-bit wrap: delays and xTaskDelayUntil() still right.
    const uint32_t now = ms();
    linuxrtos_add_tick_offset(0xFFFFFFF0u - now);
    TickType_t prev = xTaskGetTickCount();
    const TickType_t prev0 = prev;
    CHECK(prev >= 0xFFFFFFF0u - 2);
    for (int i = 0; i < 3; ++i) CHECK(xTaskDelayUntil(&prev, 10) == pdTRUE);
    CHECK(ms() < 0x1000u);   // wrapped
    CHECK(prev == static_cast<TickType_t>(prev0 + 30));   // moved by the increments, not to now
    TickType_t late = xTaskGetTickCount() - 100;
    CHECK(xTaskDelayUntil(&late, 10) == pdFALSE);   // already past: no wait
}

// ---- tasks -------------------------------------------------------------------

static std::atomic<int> g_dtorRan{0};
struct Tidy {
    ~Tidy() { ++g_dtorRan; }
};
static void deletingTask(void* arg) {
    Tidy t;
    static_cast<std::atomic<int>*>(arg)->store(1);
    vTaskDelete(nullptr);   // ends here; t's destructor runs as it unwinds
    static_cast<std::atomic<int>*>(arg)->store(2);
}

static void returningTask(void* arg) { static_cast<std::atomic<int>*>(arg)->store(1); }

static void testTasks() {
    const UBaseType_t before = uxTaskGetNumberOfTasks();
    std::atomic<int> a{0}, b{0};
    TaskHandle_t h = nullptr;
    CHECK(xTaskCreate(deletingTask, "deleter", 256, &a, tskIDLE_PRIORITY + 1, &h) == pdPASS);
    CHECK(h != nullptr);
    CHECK(eventually([&] { return g_dtorRan == 1; }));
    CHECK(a == 1);
    CHECK(xTaskCreate(returningTask, "returner", 256, &b, 1, nullptr) == pdPASS);
    CHECK(eventually([&] { return b == 1; }));
    CHECK(eventually([&] { return uxTaskGetNumberOfTasks() == before; }));
    CHECK(eTaskGetState(h) == eInvalid);   // gone: the handle is stale
    CHECK(xTaskNotifyGive(h) == pdFAIL);
    CHECK(strcmp(pcTaskGetName(nullptr), pcTaskGetName(xTaskGetCurrentTaskHandle())) == 0);
}

// ---- terminating another thread ---------------------------------------------------

static std::atomic<int> g_blockedDtor{0};
struct BlockedTidy {
    ~BlockedTidy() { ++g_blockedDtor; }
};
static void blockedOnQueue(void* arg) {
    BlockedTidy t;
    uint32_t v;
    xQueueReceive(static_cast<QueueHandle_t>(arg), &v, portMAX_DELAY);
    g_blockedDtor = 100;   // never reached
}
static void blockedInDelay(void*) {
    BlockedTidy t;
    osDelay(osWaitForever - 1);
}

static void testTerminate() {
    QueueHandle_t q = xQueueCreate(1, sizeof(uint32_t));
    osThreadId_t a = osThreadNew(blockedOnQueue, q, nullptr);
    osThreadId_t b = osThreadNew(blockedInDelay, nullptr, nullptr);
    CHECK(eventually([&] { return osThreadGetState(a) == osThreadBlocked && osThreadGetState(b) == osThreadBlocked; }));
    CHECK(osThreadTerminate(a) == osOK);
    CHECK(osThreadTerminate(b) == osOK);
    CHECK(eventually([] { return g_blockedDtor == 2; }));
    CHECK(eventually([&] { return osThreadGetState(a) == osThreadError; }));   // forgotten
    CHECK(osThreadTerminate(a) == osErrorParameter);
    // The queue is usable afterwards (its lock was released as it unwound).
    uint32_t v = 7;
    CHECK(xQueueSend(q, &v, 0) == pdPASS);
    CHECK(xQueueReceive(q, &v, 0) == pdPASS && v == 7);
    vQueueDelete(q);
}

// ---- queues -------------------------------------------------------------------------

static void testQueues() {
    QueueHandle_t q = xQueueCreate(3, sizeof(uint32_t));
    uint32_t v = 1;
    CHECK(xQueueSend(q, &v, 0) == pdPASS);
    v = 2;
    CHECK(xQueueSend(q, &v, 0) == pdPASS);
    v = 0;
    CHECK(xQueueSendToFront(q, &v, 0) == pdPASS);
    v = 9;
    const uint32_t t0 = ms();
    CHECK(xQueueSend(q, &v, 40) == errQUEUE_FULL);
    CHECK(ms() - t0 >= 40);
    CHECK(uxQueueMessagesWaiting(q) == 3 && uxQueueSpacesAvailable(q) == 0);
    CHECK(xQueuePeek(q, &v, 0) == pdPASS && v == 0);
    for (uint32_t i = 0; i < 3; ++i) CHECK(xQueueReceive(q, &v, 0) == pdPASS && v == i);
    CHECK(xQueueReceive(q, &v, 0) == errQUEUE_EMPTY);

    // A receiver woken by a sender on another thread.
    std::thread s([&] {
        vTaskDelay(20);
        uint32_t x = 42;
        xQueueSendFromISR(q, &x, nullptr);
    });
    CHECK(xQueueReceive(q, &v, 1000) == pdPASS && v == 42);
    s.join();
    CHECK(xQueueReset(q) == pdPASS);
    vQueueDelete(q);

    QueueHandle_t one = xQueueCreate(1, sizeof(uint32_t));
    v = 5;
    xQueueOverwrite(one, &v);
    v = 6;
    xQueueOverwrite(one, &v);
    CHECK(xQueueReceive(one, &v, 0) == pdPASS && v == 6);
    vQueueDelete(one);
    CHECK(xQueueCreate(0, 4) == nullptr);

    // Many producers and consumers: nothing lost, nothing twice.
    QueueHandle_t big = xQueueCreate(16, sizeof(uint32_t));
    std::atomic<uint64_t> sum{0};
    std::atomic<int> got{0};
    const int kPer = 20000, kProducers = 4;
    std::vector<std::thread> ts;
    for (int p = 0; p < kProducers; ++p)
        ts.emplace_back([&, p] {
            for (int i = 1; i <= kPer; ++i) {
                uint32_t x = static_cast<uint32_t>(p * kPer + i);
                xQueueSend(big, &x, portMAX_DELAY);
            }
        });
    for (int c = 0; c < 4; ++c)
        ts.emplace_back([&] {
            uint32_t x;
            while (got.load() < kPer * kProducers) {
                if (xQueueReceive(big, &x, 10) == pdPASS) {
                    sum += x;
                    ++got;
                }
            }
        });
    for (auto& t : ts) t.join();
    const uint64_t n = static_cast<uint64_t>(kPer) * kProducers;
    CHECK(got == static_cast<int>(n) && sum == n * (n + 1) / 2);
    vQueueDelete(big);
}

// ---- semaphores and mutexes ----------------------------------------------------------------

static void testSemaphores() {
    SemaphoreHandle_t m = xSemaphoreCreateMutex();
    CHECK(xSemaphoreTake(m, 0) == pdPASS);
    CHECK(xSemaphoreGetMutexHolder(m) == xTaskGetCurrentTaskHandle());
    BaseType_t other = pdTRUE;
    std::thread([&] { other = xSemaphoreGive(m); }).join();
    CHECK(other == pdFAIL);   // not the holder
    std::thread([&] { other = xSemaphoreTake(m, 30); }).join();
    CHECK(other == pdFAIL);   // held
    CHECK(xSemaphoreGive(m) == pdPASS);
    CHECK(xSemaphoreGive(m) == pdFAIL);   // not held

    // Mutual exclusion.
    long counter = 0;
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i)
        ts.emplace_back([&] {
            for (int k = 0; k < 5000; ++k) {
                xSemaphoreTake(m, portMAX_DELAY);
                ++counter;
                xSemaphoreGive(m);
            }
        });
    for (auto& t : ts) t.join();
    CHECK(counter == 40000);
    vSemaphoreDelete(m);

    SemaphoreHandle_t r = xSemaphoreCreateRecursiveMutex();
    CHECK(xSemaphoreTakeRecursive(r, 0) == pdPASS);
    CHECK(xSemaphoreTakeRecursive(r, 0) == pdPASS);
    CHECK(xSemaphoreGiveRecursive(r) == pdPASS);
    std::thread([&] { other = xSemaphoreTakeRecursive(r, 10); }).join();
    CHECK(other == pdFAIL);   // still held once
    CHECK(xSemaphoreGiveRecursive(r) == pdPASS);
    CHECK(xSemaphoreGiveRecursive(r) == pdFAIL);
    std::thread([&] {
        other = xSemaphoreTakeRecursive(r, 10);
        xSemaphoreGiveRecursive(r);
    }).join();
    CHECK(other == pdPASS);
    vSemaphoreDelete(r);

    SemaphoreHandle_t b = xSemaphoreCreateBinary();
    CHECK(xSemaphoreTake(b, 0) == pdFAIL);   // starts taken
    CHECK(xSemaphoreGiveFromISR(b, nullptr) == pdPASS);
    CHECK(xSemaphoreGive(b) == pdFAIL);      // already given
    CHECK(xSemaphoreTake(b, 0) == pdPASS);
    vSemaphoreDelete(b);

    SemaphoreHandle_t c = xSemaphoreCreateCounting(3, 1);
    CHECK(uxSemaphoreGetCount(c) == 1);
    CHECK(xSemaphoreGive(c) == pdPASS && xSemaphoreGive(c) == pdPASS && xSemaphoreGive(c) == pdFAIL);
    CHECK(uxSemaphoreGetCount(c) == 3);
    vSemaphoreDelete(c);
    CHECK(xSemaphoreCreateCounting(2, 3) == nullptr);
}

// ---- stream and message buffers ---------------------------------------------------------------

static void testStreamBuffers() {
    StreamBufferHandle_t s = xStreamBufferCreate(16, 5);
    uint8_t buf[32];
    // Something there: a receive returns it at once, below the trigger level.
    CHECK(xStreamBufferSend(s, "ab", 2, 0) == 2);
    uint32_t t0 = ms();
    CHECK(xStreamBufferReceive(s, buf, sizeof buf, 1000) == 2 && ms() - t0 < 100);

    // Empty: it waits for the trigger level, not the first byte.
    std::atomic<int> phase{0};
    std::thread w([&] {
        vTaskDelay(30);
        phase = 1;   // (marked before each send: the receiver may run first)
        xStreamBufferSendFromISR(s, "123", 3, nullptr);
        vTaskDelay(60);
        phase = 2;
        xStreamBufferSend(s, "45", 2, 0);
    });
    size_t n = xStreamBufferReceive(s, buf, sizeof buf, 2000);
    CHECK(phase == 2 && n == 5 && memcmp(buf, "12345", 5) == 0);
    w.join();

    // Below the trigger level at the timeout: what there is.
    xStreamBufferSend(s, "xy", 2, 0);
    xStreamBufferReceive(s, buf, 1, 0);
    xStreamBufferReceive(s, buf, 1, 0);
    std::thread w2([&] {
        vTaskDelay(20);
        xStreamBufferSend(s, "z", 1, 0);
    });
    t0 = ms();
    n = xStreamBufferReceive(s, buf, sizeof buf, 80);
    CHECK(n == 1 && buf[0] == 'z' && ms() - t0 >= 80);
    w2.join();

    // A send waits for room for all its bytes, then at the timeout writes
    // what fits.
    CHECK(xStreamBufferSend(s, "0123456789abcd", 14, 0) == 14);
    t0 = ms();
    CHECK(xStreamBufferSend(s, "WXYZ", 4, 40) == 2);
    CHECK(ms() - t0 >= 40);
    CHECK(xStreamBufferIsFull(s) == pdTRUE && xStreamBufferSpacesAvailable(s) == 0);
    std::thread r([&] {
        vTaskDelay(20);
        uint8_t b2[8];
        xStreamBufferReceive(s, b2, 8, 0);
    });
    CHECK(xStreamBufferSend(s, "QRST", 4, 1000) == 4);   // woken once 4 fit (8 did)
    r.join();
    CHECK(xStreamBufferBytesAvailable(s) == 12);
    CHECK(xStreamBufferReset(s) == pdPASS && xStreamBufferIsEmpty(s) == pdTRUE);

    // A reset is refused while a task waits on the buffer.
    std::thread blocked([&] {
        uint8_t b2[4];
        xStreamBufferReceive(s, b2, 4, 300);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(xStreamBufferReset(s) == pdFAIL);
    blocked.join();
    CHECK(xStreamBufferReset(s) == pdPASS);
    vStreamBufferDelete(s);

    // Message buffers: 4 bytes a message on top of its length.
    MessageBufferHandle_t m = xMessageBufferCreate(24);
    CHECK(xMessageBufferSend(m, "0123456789ABCDEF", 16, 0) == 16);
    CHECK(xMessageBufferSpacesAvailable(m) == 4);
    CHECK(xMessageBufferSend(m, "x", 1, 0) == 0);   // 5 needed
    CHECK(xMessageBufferNextLengthBytes(m) == 16);
    CHECK(xMessageBufferReceive(m, buf, 8, 0) == 0);   // too small: it stays
    CHECK(xMessageBufferReceive(m, buf, sizeof buf, 0) == 16 && memcmp(buf, "0123456789ABCDEF", 16) == 0);
    CHECK(xMessageBufferSend(m, "much too long for it", 21, 0) == 0);
    for (int i = 0; i < 50; ++i) {   // wrapping round the ring
        char msg[16];
        snprintf(msg, sizeof msg, "m%02d", i);
        CHECK(xMessageBufferSend(m, msg, 3, 0) == 3);
        CHECK(xMessageBufferReceive(m, buf, sizeof buf, 0) == 3 && memcmp(buf, msg, 3) == 0);
    }
    std::thread ms2([&] {
        vTaskDelay(20);
        xMessageBufferSendFromISR(m, "late", 4, nullptr);
    });
    CHECK(xMessageBufferReceive(m, buf, sizeof buf, 1000) == 4 && memcmp(buf, "late", 4) == 0);
    ms2.join();
    vMessageBufferDelete(m);
}

// ---- event groups ---------------------------------------------------------------------------

static void testEventGroups() {
    EventGroupHandle_t eg = xEventGroupCreate();
    // Two tasks waiting, clear on exit, for the same bit: both wake, and
    // each gets the bits as they were before the clear.
    std::atomic<EventBits_t> r1{0}, r2{0};
    std::thread a([&] { r1 = xEventGroupWaitBits(eg, 0x1, pdTRUE, pdFALSE, 1000); });
    std::thread b([&] { r2 = xEventGroupWaitBits(eg, 0x1, pdTRUE, pdFALSE, 1000); });
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    const EventBits_t after = xEventGroupSetBits(eg, 0x3);
    a.join();
    b.join();
    CHECK(r1 == 0x3 && r2 == 0x3);
    CHECK(after == 0x2 && xEventGroupGetBits(eg) == 0x2);   // 0x1 cleared, 0x2 kept

    // Wait for all.
    std::atomic<EventBits_t> r3{0};
    std::thread c([&] { r3 = xEventGroupWaitBits(eg, 0x6, pdFALSE, pdTRUE, 1000); });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(r3 == 0);
    xEventGroupSetBitsFromISR(eg, 0x4, nullptr);
    c.join();
    CHECK(r3 == 0x6 && xEventGroupGetBits(eg) == 0x6);

    // A timeout returns the bits as they are.
    const uint32_t t0 = ms();
    CHECK(xEventGroupWaitBits(eg, 0x8, pdTRUE, pdFALSE, 30) == 0x6);
    CHECK(ms() - t0 >= 30);
    CHECK(xEventGroupWaitBits(eg, 0x2, pdTRUE, pdFALSE, 0) == 0x6);   // met at once: cleared
    CHECK(xEventGroupClearBits(eg, 0x4) == 0x4 && xEventGroupGetBits(eg) == 0);
    vEventGroupDelete(eg);
}

// ---- notifications ------------------------------------------------------------------------

static void testNotifications() {
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 0);
    xTaskNotifyGive(me);
    xTaskNotifyGive(me);
    CHECK(ulTaskNotifyTake(pdFALSE, 0) == 2);   // decremented
    CHECK(ulTaskNotifyTake(pdTRUE, 0) == 1);
    std::thread g([&] {
        vTaskDelay(20);
        vTaskNotifyGiveFromISR(me, nullptr);
    });
    CHECK(ulTaskNotifyTake(pdTRUE, 1000) == 1);
    g.join();

    uint32_t v = 0;
    CHECK(xTaskNotify(me, 0x10, eSetBits) == pdPASS);
    CHECK(xTaskNotify(me, 0x99, eSetValueWithoutOverwrite) == pdFAIL);   // one pending
    CHECK(xTaskNotifyWait(0, 0xFFFFFFFFu, &v, 0) == pdTRUE && v == 0x10);
    CHECK(xTaskNotifyWait(0, 0, &v, 20) == pdFALSE);
}

// ---- CMSIS-RTOS2 threads and flags ---------------------------------------------------------------

static void flagsThread(void* arg) {
    auto* out = static_cast<std::atomic<uint32_t>*>(arg);
    out[0] = osThreadFlagsWait(0x3, osFlagsWaitAll, 2000);
    out[1] = osThreadFlagsWait(0x8, osFlagsWaitAny | osFlagsNoClear, 2000);
    out[2] = osThreadFlagsGet();
    out[3] = osThreadFlagsWait(0x10, osFlagsWaitAny, 0);
    out[4] = osThreadFlagsWait(0x10, osFlagsWaitAny, 20);
    out[5] = 1;
}

static void testThreadFlags() {
    std::atomic<uint32_t> out[6] = {};
    osThreadAttr_t attr = {};
    attr.name = "flags";
    attr.stack_size = 1024;
    osThreadId_t t = osThreadNew(flagsThread, out, &attr);
    CHECK(t != nullptr);
    CHECK(strcmp(osThreadGetName(t), "flags") == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    osThreadFlagsSet(t, 0x1);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    CHECK(out[0] == 0);   // all of 0x3 needed
    osThreadFlagsSet(t, 0x2 | 0x4);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    osThreadFlagsSet(t, 0x8);
    CHECK(eventually([&] { return out[5] == 1; }));
    CHECK(out[0] == 0x7);   // before the clear; 0x4 stays
    CHECK(out[1] == 0xC);
    CHECK(out[2] == 0xC);   // 0x8 not cleared (NoClear)
    CHECK(out[3] == osFlagsErrorResource);
    CHECK(out[4] == osFlagsErrorTimeout);
    CHECK(osThreadFlagsSet(t, 0x80000000u) == osFlagsErrorParameter);

    // Flags to a thread this layer didn't start (std::thread, main).
    std::atomic<osThreadId_t> fid{nullptr};
    std::atomic<uint32_t> fgot{0};
    std::thread f([&] {
        fid = osThreadGetId();
        fgot = osThreadFlagsWait(0x40, osFlagsWaitAny, 2000);
    });
    CHECK(eventually([&] { return fid.load() != nullptr; }));
    osThreadFlagsSet(fid, 0x40);
    f.join();
    CHECK(fgot == 0x40);
    osThreadFlagsClear(0xFF);
    osThreadFlagsSet(osThreadGetId(), 0x5);
    CHECK(osThreadFlagsClear(0x1) == 0x5 && osThreadFlagsGet() == 0x4);
    osThreadFlagsClear(0x4);
}

// ---- CMSIS-RTOS2 mutexes, semaphores, queues -----------------------------------------------

static void testCmsisObjects() {
    osMutexId_t m = osMutexNew(nullptr);
    CHECK(osMutexAcquire(m, 0) == osOK);
    CHECK(osMutexGetOwner(m) == osThreadGetId());
    osStatus_t st = osOK;
    std::thread([&] { st = osMutexRelease(m); }).join();
    CHECK(st == osErrorResource);
    std::thread([&] { st = osMutexAcquire(m, 0); }).join();
    CHECK(st == osErrorResource);
    std::thread([&] { st = osMutexAcquire(m, 20); }).join();
    CHECK(st == osErrorTimeout);
    CHECK(osMutexRelease(m) == osOK);
    CHECK(osMutexDelete(m) == osOK);

    osMutexAttr_t ra = {};
    ra.attr_bits = osMutexRecursive;
    osMutexId_t r = osMutexNew(&ra);
    CHECK(osMutexAcquire(r, 0) == osOK && osMutexAcquire(r, 0) == osOK);
    CHECK(osMutexRelease(r) == osOK && osMutexRelease(r) == osOK && osMutexRelease(r) == osErrorResource);
    osMutexDelete(r);

    osSemaphoreId_t s = osSemaphoreNew(2, 0, nullptr);
    CHECK(osSemaphoreAcquire(s, 0) == osErrorResource);
    CHECK(osSemaphoreRelease(s) == osOK && osSemaphoreRelease(s) == osOK && osSemaphoreRelease(s) == osErrorResource);
    CHECK(osSemaphoreGetCount(s) == 2);
    osSemaphoreDelete(s);

    osMessageQueueId_t q = osMessageQueueNew(2, 8, nullptr);
    CHECK(osMessageQueueGetCapacity(q) == 2 && osMessageQueueGetMsgSize(q) == 8);
    char msg[8] = "abcdefg";
    CHECK(osMessageQueuePut(q, msg, 0, 0) == osOK && osMessageQueuePut(q, msg, 0, 0) == osOK);
    CHECK(osMessageQueuePut(q, msg, 0, 0) == osErrorResource);
    CHECK(osMessageQueuePut(q, msg, 0, 10) == osErrorTimeout);
    CHECK(osMessageQueueGetCount(q) == 2 && osMessageQueueGetSpace(q) == 0);
    char got[8] = {};
    uint8_t prio = 9;
    CHECK(osMessageQueueGet(q, got, &prio, 0) == osOK && strcmp(got, msg) == 0 && prio == 0);
    CHECK(osMessageQueueReset(q) == osOK && osMessageQueueGetCount(q) == 0);
    CHECK(osMessageQueueGet(q, got, nullptr, 10) == osErrorTimeout);
    osMessageQueueDelete(q);
}

// ---- timers -----------------------------------------------------------------------------------

static std::atomic<int> g_once{0}, g_periodic{0}, g_selfDelete{0};
static osTimerId_t g_selfTimer = nullptr;
static void onceCb(void*) { ++g_once; }
static void periodicCb(void*) { ++g_periodic; }
static void selfDeleteCb(void*) {
    ++g_selfDelete;
    osTimerDelete(g_selfTimer);
}
static std::atomic<int> g_slowIn{0}, g_slowOut{0};
static void slowCb(void*) {
    g_slowIn = 1;
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    g_slowOut = 1;
}

static void testTimers() {
    osTimerId_t once = osTimerNew(onceCb, osTimerOnce, nullptr, nullptr);
    osTimerId_t per = osTimerNew(periodicCb, osTimerPeriodic, nullptr, nullptr);
    CHECK(osTimerStart(once, 0) == osErrorParameter);
    CHECK(osTimerStart(once, 20) == osOK && osTimerIsRunning(once) == 1);
    CHECK(osTimerStart(per, 10) == osOK);
    std::this_thread::sleep_for(std::chrono::milliseconds(205));
    CHECK(osTimerStop(per) == osOK);
    const int p = g_periodic;
    CHECK(g_once == 1 && osTimerIsRunning(once) == 0);
    CHECK(p >= 17 && p <= 21);   // 20 in 205 ms, give or take scheduling
    CHECK(osTimerStop(per) == osErrorResource);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(g_periodic == p);
    CHECK(osTimerDelete(once) == osOK && osTimerDelete(per) == osOK);

    g_selfTimer = osTimerNew(selfDeleteCb, osTimerPeriodic, nullptr, nullptr);
    osTimerStart(g_selfTimer, 5);
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    CHECK(g_selfDelete == 1);   // deleted itself in its first callback

    osTimerId_t slow = osTimerNew(slowCb, osTimerOnce, nullptr, nullptr);
    osTimerStart(slow, 1);
    CHECK(eventually([] { return g_slowIn == 1; }));
    CHECK(osTimerDelete(slow) == osOK);   // waits for the callback
    CHECK(g_slowOut == 1);
}

// ---- stacks and the heap -----------------------------------------------------------------------

static std::atomic<uint32_t> g_space{0}, g_size{0};
static void touchStack(void* arg) {
    const size_t bytes = reinterpret_cast<size_t>(arg);
    volatile char* big = static_cast<volatile char*>(__builtin_alloca(bytes));
    for (size_t i = 0; i < bytes; i += 512) big[i] = 1;
    g_size = osThreadGetStackSize(osThreadGetId());
    g_space = osThreadGetStackSpace(osThreadGetId());
}

static void testStacks() {
    osThreadAttr_t a = {};
    a.stack_size = 4096;   // x4 = 16 KiB < 64 KiB: 64 KiB
    g_space = 0;
    osThreadNew(touchStack, reinterpret_cast<void*>(48 * 1024), &a);
    CHECK(eventually([] { return g_space != 0; }));
    const uint32_t deep = g_space, size = g_size;
    CHECK(size >= 64 * 1024);   // (sanitizers make stacks bigger)
    CHECK(deep < size - 48 * 1024);
    // A new thread, likely on the same (reused) stack, that touches little:
    // its figure is its own.
    g_space = 0;
    osThreadNew(touchStack, reinterpret_cast<void*>(1024), &a);
    CHECK(eventually([] { return g_space != 0; }));
    CHECK(g_space > size - 24 * 1024);
    std::printf("stack: %u bytes, %u unused after 48 KiB, %u after 1 KiB\n", size, deep, g_space.load());
}

static void testHeap() {
    linuxrtos_stats_t s0;
    linuxrtos_get_stats(&s0);
    void* a = pvPortMalloc(1000);
    CHECK(a != nullptr && (reinterpret_cast<uintptr_t>(a) & 15) == 0);
    CHECK(xPortGetFreeHeapSize() <= s0.heapSize - s0.heapUsed - 1000);
    CHECK(pvPortMalloc(0) == nullptr);
    CHECK(pvPortMalloc(s0.heapSize) == nullptr);   // past the limit
    linuxrtos_stats_t s1;
    linuxrtos_get_stats(&s1);
    CHECK(s1.heapFailures == s0.heapFailures + 1);
    CHECK(s1.heapMinFree <= s1.heapSize - s1.heapUsed);
    vPortFree(a);
    linuxrtos_get_stats(&s1);
    CHECK(s1.heapUsed == s0.heapUsed);
}

// ---- critical sections ---------------------------------------------------------------------------

static void testCritical() {
    long n = 0;
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; ++i)
        ts.emplace_back([&] {
            for (int k = 0; k < 10000; ++k) {
                taskENTER_CRITICAL();
                taskENTER_CRITICAL();   // nests
                ++n;
                taskEXIT_CRITICAL();
                taskEXIT_CRITICAL();
            }
        });
    for (auto& t : ts) t.join();
    CHECK(n == 40000);
}

int main() {
    testKernelGate();
    testTicks();
    testTasks();
    testTerminate();
    testQueues();
    testSemaphores();
    testStreamBuffers();
    testEventGroups();
    testNotifications();
    testThreadFlags();
    testCmsisObjects();
    testTimers();
    testStacks();
    testHeap();
    testCritical();

    linuxrtos_request_stop();
    g_kernel.join();
    std::printf("linux_rtos_test: %d checks, %d failures\n", g_checks.load(), g_failures.load());
    return g_failures == 0 ? 0 : 1;
}
