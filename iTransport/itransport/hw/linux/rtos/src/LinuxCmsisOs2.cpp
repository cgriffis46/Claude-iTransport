// CMSIS-RTOS2 (ARM's cmsis_os2.h, V2.1.3) on the Linux RTOS layer, laid
// out as hw/esp32's EspIdfCmsisOs2.cpp: what this codebase calls (kernel,
// threads, thread flags, delays, mutexes, semaphores, message queues,
// timers). Anything else fails to link.
//
// Mutexes, semaphores and message queues are the FreeRTOS objects of
// LinuxRtos.cpp, as CMSIS-FreeRTOS makes them. Thread flags are their own
// 31 bits in the thread (not a FreeRTOS notification), so they never mix
// with ulTaskNotifyTake(). Ticks are 1 ms. A thread's cb_mem and stack_mem
// are not used (a pthread can't run on a few KB of static memory); its
// stack_size is (see LinuxRtos.h's stack policy). Priorities are kept and
// ignored. Message priorities are ignored (FIFO), as CMSIS-FreeRTOS does.
#include <sched.h>
#include <string.h>

#include <algorithm>
#include <new>
#include <vector>

#include "LinuxRtosCore.h"
#include "cmsis_os2.h"
#include "queue.h"
#include "semphr.h"

using namespace linuxrtos::detail;

namespace {
linuxrtos_thread* T(osThreadId_t id) { return static_cast<linuxrtos_thread*>(id); }
constexpr uint32_t kDefaultStackBytes = 512;   // CMSIS-FreeRTOS: configMINIMAL_STACK_SIZE words
}  // namespace

extern "C" {

// ---- kernel ------------------------------------------------------------------

osStatus_t osKernelInitialize(void) { return kernelInitialize() ? osOK : osError; }

osKernelState_t osKernelGetState(void) {
    switch (kernelState()) {
        case 0: return osKernelInactive;
        case 1: return osKernelReady;
        default: return osKernelRunning;
    }
}

// Lets the threads made since osKernelInitialize() run, then blocks until
// linuxrtos_request_stop() and returns osOK (an MCU's never returns).
osStatus_t osKernelStart(void) {
    if (kernelState() != 1) return osError;
    kernelStartAndWait();
    return osOK;
}

osStatus_t osKernelGetInfo(osVersion_t* version, char* id_buf, uint32_t id_size) {
    if (version) {
        version->api = 20010003u;      // 2.1.3
        version->kernel = 10050001u;   // the FreeRTOS behaviour followed: 10.5.1
    }
    if (id_buf && id_size) {
        strncpy(id_buf, "Linux RTOS layer", id_size - 1);
        id_buf[id_size - 1] = '\0';
    }
    return osOK;
}

uint32_t osKernelGetTickCount(void) { return tickNow(); }
uint32_t osKernelGetTickFreq(void) { return configTICK_RATE_HZ; }

// ---- threads -----------------------------------------------------------------

osThreadId_t osThreadNew(osThreadFunc_t func, void* argument, const osThreadAttr_t* attr) {
    if (func == nullptr) return nullptr;
    if (attr && (attr->attr_bits & osThreadJoinable)) return nullptr;   // not offered (nor by CMSIS-FreeRTOS)
    const uint32_t stack = (attr && attr->stack_size) ? attr->stack_size : kDefaultStackBytes;
    const uint32_t prio = (attr && attr->priority != osPriorityNone) ? attr->priority : osPriorityNormal;
    return createThread(func, argument, attr ? attr->name : nullptr, stack, prio);
}

osThreadId_t osThreadGetId(void) { return self(); }

const char* osThreadGetName(osThreadId_t thread_id) {
    const char* n = nullptr;
    withThread(T(thread_id), [&](linuxrtos_thread* t) { n = t->name; });
    return n;
}

osThreadState_t osThreadGetState(osThreadId_t thread_id) {
    int s = -1;
    withThread(T(thread_id), [&](linuxrtos_thread* t) { s = t->state.load(); });
    switch (s) {
        case eRunning: return osThreadRunning;
        case eReady: return osThreadReady;
        case eBlocked: return osThreadBlocked;
        case eDeleted: return osThreadTerminated;
        default: return osThreadError;
    }
}

uint32_t osThreadGetStackSize(osThreadId_t thread_id) {
    uint32_t s = 0;
    withThread(T(thread_id), [&](linuxrtos_thread* t) { s = static_cast<uint32_t>(t->stackGiven); });
    return s;
}

// Bytes never touched, in whole pages (mincore()).
uint32_t osThreadGetStackSpace(osThreadId_t thread_id) {
    return static_cast<uint32_t>(stackUnusedBytes(T(thread_id)));
}

osStatus_t osThreadSetPriority(osThreadId_t thread_id, osPriority_t priority) {
    if (priority < osPriorityIdle || priority > osPriorityISR) return osErrorParameter;
    const bool ok = withThread(T(thread_id), [&](linuxrtos_thread* t) { t->priority.store(priority); });
    return ok ? osOK : osErrorParameter;
}

osPriority_t osThreadGetPriority(osThreadId_t thread_id) {
    uint32_t p = osPriorityError;
    withThread(T(thread_id), [&](linuxrtos_thread* t) { p = t->priority.load(); });
    return static_cast<osPriority_t>(p);
}

osStatus_t osThreadYield(void) {
    sched_yield();
    return osOK;
}

void osThreadExit(void) { exitSelf(); }

// Itself: at once. Another thread: at its next blocking call into this
// layer (it can't be stopped safely anywhere else).
osStatus_t osThreadTerminate(osThreadId_t thread_id) {
    if (thread_id == nullptr) return osErrorParameter;
    if (T(thread_id) == self()) exitSelf();
    return terminate(T(thread_id)) ? osOK : osErrorParameter;
}

uint32_t osThreadGetCount(void) { return threadCount(); }

// ---- thread flags --------------------------------------------------------------

uint32_t osThreadFlagsSet(osThreadId_t thread_id, uint32_t flags) {
    if ((flags & osFlagsError) != 0) return osFlagsErrorParameter;
    uint32_t now = osFlagsErrorParameter;
    withThread(T(thread_id), [&](linuxrtos_thread* t) {
        std::lock_guard<std::mutex> l(t->m);
        t->flags |= flags;
        now = t->flags;
        t->cv.notify_all();
    });
    return now;
}

uint32_t osThreadFlagsClear(uint32_t flags) {
    if ((flags & osFlagsError) != 0) return osFlagsErrorParameter;
    linuxrtos_thread* me = self();
    std::lock_guard<std::mutex> l(me->m);
    const uint32_t before = me->flags;
    me->flags &= ~flags;
    return before;
}

uint32_t osThreadFlagsGet(void) {
    linuxrtos_thread* me = self();
    std::lock_guard<std::mutex> l(me->m);
    return me->flags;
}

// The flags as they were before the ones waited for were cleared (not
// cleared with osFlagsNoClear); other flags stay set.
uint32_t osThreadFlagsWait(uint32_t flags, uint32_t options, uint32_t timeout) {
    if ((flags & osFlagsError) != 0 || flags == 0) return osFlagsErrorParameter;
    const bool all = (options & osFlagsWaitAll) != 0;
    linuxrtos_thread* me = self();
    std::unique_lock<std::mutex> l(me->m);
    auto met = [&] { return all ? (me->flags & flags) == flags : (me->flags & flags) != 0; };
    if (!met()) {
        if (timeout == 0) return osFlagsErrorResource;
        if (!waitOn(me, l, me->cv, deadlineIn(timeout), met)) return osFlagsErrorTimeout;
    }
    const uint32_t now = me->flags;
    if ((options & osFlagsNoClear) == 0) me->flags &= ~(now & flags);
    return now;
}

// ---- delays ---------------------------------------------------------------------

osStatus_t osDelay(uint32_t ticks) {
    if (ticks != 0) vTaskDelay(ticks);
    return osOK;
}

osStatus_t osDelayUntil(uint32_t ticks) {
    const uint32_t delay = ticks - tickNow();
    if (delay == 0 || delay > 0x7FFFFFFFu) return osErrorParameter;   // now or in the past
    vTaskDelay(delay);
    return osOK;
}

// ---- mutexes ----------------------------------------------------------------------

osMutexId_t osMutexNew(const osMutexAttr_t* attr) {
    const bool recursive = attr && (attr->attr_bits & osMutexRecursive);
    return recursive ? xSemaphoreCreateRecursiveMutex() : xSemaphoreCreateMutex();
}

static bool isRecursive(SemaphoreHandle_t s) {
    return s->kind == QueueDefinition::Recursive;
}

osStatus_t osMutexAcquire(osMutexId_t mutex_id, uint32_t timeout) {
    SemaphoreHandle_t s = static_cast<SemaphoreHandle_t>(mutex_id);
    if (s == nullptr) return osErrorParameter;
    const BaseType_t ok = isRecursive(s) ? xSemaphoreTakeRecursive(s, timeout) : xSemaphoreTake(s, timeout);
    if (ok == pdPASS) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

osStatus_t osMutexRelease(osMutexId_t mutex_id) {
    SemaphoreHandle_t s = static_cast<SemaphoreHandle_t>(mutex_id);
    if (s == nullptr) return osErrorParameter;
    const BaseType_t ok = isRecursive(s) ? xSemaphoreGiveRecursive(s) : xSemaphoreGive(s);
    return ok == pdPASS ? osOK : osErrorResource;
}

osThreadId_t osMutexGetOwner(osMutexId_t mutex_id) {
    if (mutex_id == nullptr) return nullptr;
    return xSemaphoreGetMutexHolder(static_cast<SemaphoreHandle_t>(mutex_id));
}

osStatus_t osMutexDelete(osMutexId_t mutex_id) {
    if (mutex_id == nullptr) return osErrorParameter;
    vSemaphoreDelete(static_cast<SemaphoreHandle_t>(mutex_id));
    return osOK;
}

// ---- semaphores ----------------------------------------------------------------------

osSemaphoreId_t osSemaphoreNew(uint32_t max_count, uint32_t initial_count, const osSemaphoreAttr_t*) {
    if (max_count == 0 || initial_count > max_count) return nullptr;
    return xSemaphoreCreateCounting(max_count, initial_count);
}

osStatus_t osSemaphoreAcquire(osSemaphoreId_t semaphore_id, uint32_t timeout) {
    if (semaphore_id == nullptr) return osErrorParameter;
    if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(semaphore_id), timeout) == pdPASS) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

osStatus_t osSemaphoreRelease(osSemaphoreId_t semaphore_id) {
    if (semaphore_id == nullptr) return osErrorParameter;
    return xSemaphoreGive(static_cast<SemaphoreHandle_t>(semaphore_id)) == pdPASS ? osOK : osErrorResource;
}

uint32_t osSemaphoreGetCount(osSemaphoreId_t semaphore_id) {
    if (semaphore_id == nullptr) return 0;
    return static_cast<uint32_t>(uxSemaphoreGetCount(static_cast<SemaphoreHandle_t>(semaphore_id)));
}

osStatus_t osSemaphoreDelete(osSemaphoreId_t semaphore_id) {
    if (semaphore_id == nullptr) return osErrorParameter;
    vSemaphoreDelete(static_cast<SemaphoreHandle_t>(semaphore_id));
    return osOK;
}

// ---- message queues --------------------------------------------------------------------

osMessageQueueId_t osMessageQueueNew(uint32_t msg_count, uint32_t msg_size, const osMessageQueueAttr_t*) {
    if (msg_count == 0 || msg_size == 0) return nullptr;
    return xQueueCreate(msg_count, msg_size);
}

osStatus_t osMessageQueuePut(osMessageQueueId_t mq_id, const void* msg_ptr, uint8_t, uint32_t timeout) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr || msg_ptr == nullptr) return osErrorParameter;
    if (xQueueSendToBack(q, msg_ptr, timeout) == pdPASS) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

osStatus_t osMessageQueueGet(osMessageQueueId_t mq_id, void* msg_ptr, uint8_t* msg_prio, uint32_t timeout) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr || msg_ptr == nullptr) return osErrorParameter;
    if (xQueueReceive(q, msg_ptr, timeout) == pdPASS) {
        if (msg_prio) *msg_prio = 0;
        return osOK;
    }
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

uint32_t osMessageQueueGetCapacity(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    return q ? static_cast<uint32_t>(q->length) : 0;
}

uint32_t osMessageQueueGetMsgSize(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    return q ? static_cast<uint32_t>(q->item) : 0;
}

uint32_t osMessageQueueGetCount(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    return q ? static_cast<uint32_t>(uxQueueMessagesWaiting(q)) : 0;
}

uint32_t osMessageQueueGetSpace(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    return q ? static_cast<uint32_t>(uxQueueSpacesAvailable(q)) : 0;
}

osStatus_t osMessageQueueReset(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr) return osErrorParameter;
    xQueueReset(q);
    return osOK;
}

osStatus_t osMessageQueueDelete(osMessageQueueId_t mq_id) {
    if (mq_id == nullptr) return osErrorParameter;
    vQueueDelete(static_cast<QueueHandle_t>(mq_id));
    return osOK;
}

}  // extern "C"

// ---- timers ------------------------------------------------------------------------------
// One service thread (made with the first timer; like FreeRTOS's timer
// task it waits for the kernel's start) runs every callback, one at a
// time. A periodic timer's next expiry is its last plus the period, so a
// late callback catches up, as FreeRTOS's prvReloadTimer does.

namespace {

struct Timer {
    osTimerFunc_t fn;
    void* arg;
    osTimerType_t type;
    uint32_t period = 0;
    bool running = false;
    bool deleted = false;
    Clock::time_point due;
    char name[32] = {};
};

struct TimerService {
    std::mutex m;
    std::condition_variable cv;
    std::vector<Timer*> timers;
    Timer* inCallback = nullptr;
    linuxrtos_thread* thread = nullptr;
    bool started = false;
};

TimerService& ts() {
    static TimerService* p = new TimerService;
    return *p;
}

void timerThread(void*) {
    TimerService& s = ts();
    std::unique_lock<std::mutex> l(s.m);
    for (;;) {
        Timer* next = nullptr;
        for (Timer* t : s.timers) {
            if (t->running && (next == nullptr || t->due < next->due)) next = t;
        }
        if (next == nullptr) {
            s.cv.wait(l);
            continue;
        }
        if (Clock::now() < next->due) {
            s.cv.wait_until(l, next->due);
            continue;
        }
        if (next->type == osTimerPeriodic) {
            next->due += std::chrono::milliseconds(next->period);
        } else {
            next->running = false;
        }
        s.inCallback = next;
        osTimerFunc_t fn = next->fn;
        void* arg = next->arg;
        l.unlock();
        fn(arg);
        l.lock();
        s.inCallback = nullptr;
        if (next->deleted) delete next;
        s.cv.notify_all();
    }
}

}  // namespace

extern "C" {

osTimerId_t osTimerNew(osTimerFunc_t func, osTimerType_t type, void* argument, const osTimerAttr_t* attr) {
    if (func == nullptr || (type != osTimerOnce && type != osTimerPeriodic)) return nullptr;
    Timer* t = new (std::nothrow) Timer;
    if (t == nullptr) return nullptr;
    t->fn = func;
    t->arg = argument;
    t->type = type;
    if (attr && attr->name) strncpy(t->name, attr->name, sizeof t->name - 1);
    TimerService& s = ts();
    bool start = false;
    {
        std::lock_guard<std::mutex> l(s.m);
        s.timers.push_back(t);
        if (!s.started) start = s.started = true;
    }
    if (start) {
        linuxrtos_thread* th = createThread(timerThread, nullptr, "Tmr Svc", 2048, osPriorityAboveNormal);
        std::lock_guard<std::mutex> l(s.m);
        s.thread = th;
        if (th == nullptr) s.started = false;
    }
    return t;
}

const char* osTimerGetName(osTimerId_t timer_id) {
    return timer_id ? static_cast<Timer*>(timer_id)->name : nullptr;
}

osStatus_t osTimerStart(osTimerId_t timer_id, uint32_t ticks) {
    Timer* t = static_cast<Timer*>(timer_id);
    if (t == nullptr || ticks == 0) return osErrorParameter;
    TimerService& s = ts();
    std::lock_guard<std::mutex> l(s.m);
    if (s.thread == nullptr) return osErrorResource;
    t->period = ticks;
    t->due = Clock::now() + std::chrono::milliseconds(ticks);
    t->running = true;
    s.cv.notify_all();
    return osOK;
}

osStatus_t osTimerStop(osTimerId_t timer_id) {
    Timer* t = static_cast<Timer*>(timer_id);
    if (t == nullptr) return osErrorParameter;
    TimerService& s = ts();
    std::lock_guard<std::mutex> l(s.m);
    if (!t->running) return osErrorResource;
    t->running = false;
    s.cv.notify_all();
    return osOK;
}

uint32_t osTimerIsRunning(osTimerId_t timer_id) {
    Timer* t = static_cast<Timer*>(timer_id);
    if (t == nullptr) return 0;
    std::lock_guard<std::mutex> l(ts().m);
    return t->running ? 1u : 0u;
}

// From its own callback: freed once the callback returns. From another
// thread while its callback runs: waits for it to return.
osStatus_t osTimerDelete(osTimerId_t timer_id) {
    Timer* t = static_cast<Timer*>(timer_id);
    if (t == nullptr) return osErrorParameter;
    TimerService& s = ts();
    linuxrtos_thread* me = self();
    std::unique_lock<std::mutex> l(s.m);
    const bool fromService = (me == s.thread);
    s.timers.erase(std::remove(s.timers.begin(), s.timers.end(), t), s.timers.end());
    t->running = false;
    if (s.inCallback == t) {
        if (fromService) {
            t->deleted = true;
            return osOK;
        }
        s.cv.wait(l, [&] { return s.inCallback != t; });
    }
    delete t;
    s.cv.notify_all();
    return osOK;
}

}  // extern "C"
