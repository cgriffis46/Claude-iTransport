// CMSIS-RTOS2 on ESP-IDF's FreeRTOS: the calls this codebase makes
// (FreeRtosTransport, the drivers' x* variants, iDisplay's xGui and its
// timers), so they run on an ESP32 unchanged. The API is ARM's own
// cmsis_os2.h (V2.1.3, Apache-2.0, copied unchanged into hw/esp32/inc);
// the mapping onto FreeRTOS follows ARM's CMSIS-FreeRTOS from general
// knowledge of it, not a copy of it.
//
// Implemented: osKernelGetState/Start/GetTickCount/GetTickFreq,
// osThreadNew/GetId/Yield, osThreadFlagsSet/Clear/Get/Wait,
// osDelay/osDelayUntil, osMutexNew/Acquire/Release/Delete,
// osMessageQueueNew/Put/Get/GetCount/GetSpace/Delete,
// osTimerNew/Start/Stop/IsRunning/Delete. Nothing else in cmsis_os2.h is
// defined: a call to it fails to link, rather than doing something
// half right.
//
// Things to know:
//  * Ticks are FreeRTOS ticks, as in CMSIS. The drivers pass ms to
//    osDelay() and take osKernelGetTickCount() as ms, so an application
//    using them sets CONFIG_FREERTOS_HZ=1000 (ESP-IDF's default is 100).
//  * Stacks: osThreadAttr_t::stack_size is bytes, as CMSIS says; it is
//    divided by sizeof(StackType_t), which is 1 on ESP-IDF (its stacks are
//    counted in bytes) and a word on vanilla FreeRTOS. 4096 bytes when 0.
//  * Priorities: CMSIS's 1..56 divided by 4, so osPriorityNormal (24) is
//    FreeRTOS 6, BelowNormal 4, AboveNormal 8, High 10, Realtime 12; capped
//    at configMAX_PRIORITIES - 1 (24 on ESP-IDF). That keeps them under
//    ESP-IDF's own Wi-Fi (23), lwIP (18) and esp_timer (22) tasks.
//  * Threads may not return (FreeRTOS tasks can't; ESP-IDF aborts). The
//    ones here loop for ever.
//  * Thread flags are the task's notification value at the last index
//    (configTASK_NOTIFICATION_ARRAY_ENTRIES - 1). With 2 or more entries
//    (CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES) they stay apart
//    from index 0, which ESP-IDF and FreeRTOS's own stream buffers use.
//  * No static allocation: cb_mem and stack_mem must be null (refused
//    otherwise). Mutexes, queues, timers and threads come from the
//    FreeRTOS heap; each timer also takes 8 bytes from the C heap. All are
//    made once at start-up here (the exception CLAUDE.md allows).
//  * From an interrupt: osThreadFlagsSet, osKernelGetTickCount,
//    osMessageQueuePut/Get (timeout 0) and GetCount/GetSpace, osThreadGetId,
//    as CMSIS allows. The rest return osErrorISR (or null) there.
//
// Host test: test/esp32/esp32_cmsis_os2_test.cpp, against FreeRTOS's own
// kernel on its POSIX port (-DFREERTOS_KERNEL_DIR).
#include "cmsis_os2.h"
#include <new>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/timers.h"

namespace {

constexpr UBaseType_t kFlagsIndex = configTASK_NOTIFICATION_ARRAY_ENTRIES - 1;
constexpr uint32_t    kDefaultStackBytes = 4096;

inline bool inIsr() { return xPortInIsrContext() != pdFALSE; }

// Recursive mutexes are told apart by the handle's low bit (FreeRTOS
// handles are at least 4 byte aligned), as CMSIS-FreeRTOS does.
inline SemaphoreHandle_t mutexHandle(osMutexId_t id) {
    return reinterpret_cast<SemaphoreHandle_t>(reinterpret_cast<uintptr_t>(id) & ~uintptr_t(1));
}
inline bool mutexRecursive(osMutexId_t id) { return (reinterpret_cast<uintptr_t>(id) & 1u) != 0; }

UBaseType_t toFreeRtosPriority(osPriority_t p) {
    if (p == osPriorityNone) p = osPriorityNormal;
    UBaseType_t f = static_cast<UBaseType_t>(p) / 4;
    if (f >= configMAX_PRIORITIES) f = configMAX_PRIORITIES - 1;
    return f;
}

struct TimerCallback {
    osTimerFunc_t func;
    void*         arg;
};

void timerTrampoline(TimerHandle_t t) {
    const TimerCallback* cb = static_cast<const TimerCallback*>(pvTimerGetTimerID(t));
    if (cb != nullptr && cb->func != nullptr) cb->func(cb->arg);
}

}  // namespace

// ---- kernel ----------------------------------------------------------------

osKernelState_t osKernelGetState(void) {
    switch (xTaskGetSchedulerState()) {
    case taskSCHEDULER_RUNNING:     return osKernelRunning;
    case taskSCHEDULER_SUSPENDED:   return osKernelLocked;
    case taskSCHEDULER_NOT_STARTED: return osKernelInactive;
    default:                        return osKernelError;
    }
}

// ESP-IDF starts the scheduler before app_main(): there is nothing to
// start, and CMSIS says starting a running kernel is an error.
osStatus_t osKernelStart(void) {
    if (inIsr()) return osErrorISR;
    return osKernelGetState() == osKernelRunning ? osError : osErrorResource;
}

uint32_t osKernelGetTickCount(void) {
    return inIsr() ? static_cast<uint32_t>(xTaskGetTickCountFromISR())
                   : static_cast<uint32_t>(xTaskGetTickCount());
}

uint32_t osKernelGetTickFreq(void) { return configTICK_RATE_HZ; }

// ---- threads ---------------------------------------------------------------

osThreadId_t osThreadNew(osThreadFunc_t func, void* argument, const osThreadAttr_t* attr) {
    if (func == nullptr || inIsr()) return nullptr;
    const char*  name = "cmsis";
    uint32_t     stackBytes = kDefaultStackBytes;
    osPriority_t prio = osPriorityNormal;
    if (attr != nullptr) {
        if (attr->cb_mem != nullptr || attr->stack_mem != nullptr) return nullptr;   // no static allocation
        if (attr->name != nullptr) name = attr->name;
        if (attr->stack_size != 0) stackBytes = attr->stack_size;
        if (attr->priority != osPriorityNone) prio = attr->priority;
        if (prio < osPriorityIdle || prio > osPriorityISR) return nullptr;
    }
    TaskHandle_t h = nullptr;
    const uint32_t depth = (stackBytes + sizeof(StackType_t) - 1) / sizeof(StackType_t);
    if (xTaskCreate(func, name, depth, argument, toFreeRtosPriority(prio), &h) != pdPASS) return nullptr;
    return static_cast<osThreadId_t>(h);
}

osThreadId_t osThreadGetId(void) {
    return static_cast<osThreadId_t>(xTaskGetCurrentTaskHandle());
}

osStatus_t osThreadYield(void) {
    if (inIsr()) return osErrorISR;
    taskYIELD();
    return osOK;
}

// ---- thread flags ----------------------------------------------------------
// The flags are the notification value at kFlagsIndex. FreeRTOS's notify
// wait blocks whenever no notification is pending, even with the bits
// wanted already in the value (left there by an earlier wait for other
// bits, say), so a wait reads the value first and blocks only when it
// isn't satisfied; bits are cleared only when a wait succeeds, as CMSIS
// says.

uint32_t osThreadFlagsSet(osThreadId_t thread_id, uint32_t flags) {
    TaskHandle_t h = static_cast<TaskHandle_t>(thread_id);
    if (h == nullptr || (flags & osFlagsError) != 0) return osFlagsErrorParameter;
    uint32_t before = 0;
    if (inIsr()) {
        BaseType_t woken = pdFALSE;
        xTaskNotifyAndQueryIndexedFromISR(h, kFlagsIndex, flags, eSetBits, &before, &woken);
        portYIELD_FROM_ISR(woken);
    } else {
        xTaskNotifyAndQueryIndexed(h, kFlagsIndex, flags, eSetBits, &before);
    }
    return before | flags;   // the flags now set (unless the thread took them already)
}

uint32_t osThreadFlagsClear(uint32_t flags) {
    if (inIsr()) return osFlagsErrorISR;
    if ((flags & osFlagsError) != 0) return osFlagsErrorParameter;
    return ulTaskNotifyValueClearIndexed(nullptr, kFlagsIndex, flags);   // the flags before
}

uint32_t osThreadFlagsGet(void) {
    if (inIsr()) return osFlagsErrorISR;
    return ulTaskNotifyValueClearIndexed(nullptr, kFlagsIndex, 0);
}

// Waits for any (or all) of `flags`. Returns the flags as they were before
// the ones waited for were cleared (not cleared with osFlagsNoClear), or
// an error; other bits stay set.
uint32_t osThreadFlagsWait(uint32_t flags, uint32_t options, uint32_t timeout) {
    if (inIsr()) return osFlagsErrorISR;
    if ((flags & osFlagsError) != 0 || flags == 0) return osFlagsErrorParameter;
    const bool all = (options & osFlagsWaitAll) != 0;
    const bool noClear = (options & osFlagsNoClear) != 0;
    const TickType_t start = xTaskGetTickCount();
    for (;;) {
        // Read and (if satisfied) clear in one critical section each; a
        // flag set in between makes a notification pending, so the wait
        // below returns at once and this is looked at again.
        const uint32_t now = ulTaskNotifyValueClearIndexed(nullptr, kFlagsIndex, 0);
        const uint32_t got = now & flags;
        if (all ? got == flags : got != 0) {
            return noClear ? now : ulTaskNotifyValueClearIndexed(nullptr, kFlagsIndex, got);
        }
        TickType_t wait = 0;
        if (timeout == osWaitForever) {
            wait = portMAX_DELAY;
        } else if (timeout != 0) {
            const TickType_t gone = xTaskGetTickCount() - start;
            if (gone >= timeout) return osFlagsErrorTimeout;
            wait = timeout - gone;
        } else {
            return osFlagsErrorResource;
        }
        uint32_t ignored = 0;
        // Clears nothing; only waits for something to be set.
        xTaskNotifyWaitIndexed(kFlagsIndex, 0, 0, &ignored, wait);
    }
}

// ---- delays ----------------------------------------------------------------

osStatus_t osDelay(uint32_t ticks) {
    if (inIsr()) return osErrorISR;
    if (ticks != 0) vTaskDelay(ticks);
    return osOK;
}

osStatus_t osDelayUntil(uint32_t ticks) {
    if (inIsr()) return osErrorISR;
    const TickType_t now = xTaskGetTickCount();
    const TickType_t delay = static_cast<TickType_t>(ticks) - now;
    if (delay == 0 || delay > (TickType_t)0x7FFFFFFF) return osErrorParameter;   // now or in the past
    vTaskDelay(delay);
    return osOK;
}

// ---- mutexes ---------------------------------------------------------------

osMutexId_t osMutexNew(const osMutexAttr_t* attr) {
    if (inIsr()) return nullptr;
    bool recursive = false;
    if (attr != nullptr) {
        if (attr->cb_mem != nullptr) return nullptr;
        recursive = (attr->attr_bits & osMutexRecursive) != 0;
        // osMutexPrioInherit: FreeRTOS mutexes always inherit.
        // osMutexRobust: no FreeRTOS equivalent (a task that ends holding
        // one keeps it); accepted and ignored.
    }
    SemaphoreHandle_t h = recursive ? xSemaphoreCreateRecursiveMutex() : xSemaphoreCreateMutex();
    if (h == nullptr) return nullptr;
    return reinterpret_cast<osMutexId_t>(reinterpret_cast<uintptr_t>(h) | (recursive ? 1u : 0u));
}

osStatus_t osMutexAcquire(osMutexId_t mutex_id, uint32_t timeout) {
    if (inIsr()) return osErrorISR;
    if (mutex_id == nullptr) return osErrorParameter;
    SemaphoreHandle_t h = mutexHandle(mutex_id);
    const BaseType_t ok = mutexRecursive(mutex_id) ? xSemaphoreTakeRecursive(h, timeout) : xSemaphoreTake(h, timeout);
    if (ok == pdPASS) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

osStatus_t osMutexRelease(osMutexId_t mutex_id) {
    if (inIsr()) return osErrorISR;
    if (mutex_id == nullptr) return osErrorParameter;
    SemaphoreHandle_t h = mutexHandle(mutex_id);
    if (mutexRecursive(mutex_id)) {
        return xSemaphoreGiveRecursive(h) == pdPASS ? osOK : osErrorResource;   // checks the owner itself
    }
    // A plain mutex given by a task that doesn't hold it trips a kernel
    // assert (xTaskPriorityDisinherit); CMSIS says osErrorResource.
    if (xSemaphoreGetMutexHolder(h) != xTaskGetCurrentTaskHandle()) return osErrorResource;
    return xSemaphoreGive(h) == pdPASS ? osOK : osErrorResource;
}

osStatus_t osMutexDelete(osMutexId_t mutex_id) {
    if (inIsr()) return osErrorISR;
    if (mutex_id == nullptr) return osErrorParameter;
    vSemaphoreDelete(mutexHandle(mutex_id));
    return osOK;
}

// ---- message queues --------------------------------------------------------

osMessageQueueId_t osMessageQueueNew(uint32_t msg_count, uint32_t msg_size, const osMessageQueueAttr_t* attr) {
    if (inIsr() || msg_count == 0 || msg_size == 0) return nullptr;
    if (attr != nullptr && (attr->cb_mem != nullptr || attr->mq_mem != nullptr)) return nullptr;
    return static_cast<osMessageQueueId_t>(xQueueCreate(msg_count, msg_size));
}

// msg_prio is ignored, as in CMSIS-FreeRTOS: FIFO order.
osStatus_t osMessageQueuePut(osMessageQueueId_t mq_id, const void* msg_ptr, uint8_t msg_prio, uint32_t timeout) {
    (void)msg_prio;
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr || msg_ptr == nullptr) return osErrorParameter;
    if (inIsr()) {
        if (timeout != 0) return osErrorParameter;
        BaseType_t woken = pdFALSE;
        if (xQueueSendToBackFromISR(q, msg_ptr, &woken) != pdTRUE) return osErrorResource;
        portYIELD_FROM_ISR(woken);
        return osOK;
    }
    if (xQueueSendToBack(q, msg_ptr, timeout) == pdTRUE) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

osStatus_t osMessageQueueGet(osMessageQueueId_t mq_id, void* msg_ptr, uint8_t* msg_prio, uint32_t timeout) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr || msg_ptr == nullptr) return osErrorParameter;
    if (msg_prio != nullptr) *msg_prio = 0;
    if (inIsr()) {
        if (timeout != 0) return osErrorParameter;
        BaseType_t woken = pdFALSE;
        if (xQueueReceiveFromISR(q, msg_ptr, &woken) != pdTRUE) return osErrorResource;
        portYIELD_FROM_ISR(woken);
        return osOK;
    }
    if (xQueueReceive(q, msg_ptr, timeout) == pdTRUE) return osOK;
    return timeout == 0 ? osErrorResource : osErrorTimeout;
}

uint32_t osMessageQueueGetCount(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr) return 0;
    return static_cast<uint32_t>(inIsr() ? uxQueueMessagesWaitingFromISR(q) : uxQueueMessagesWaiting(q));
}

uint32_t osMessageQueueGetSpace(osMessageQueueId_t mq_id) {
    QueueHandle_t q = static_cast<QueueHandle_t>(mq_id);
    if (q == nullptr) return 0;
    if (inIsr()) return 0;   // uxQueueSpacesAvailable() has no FromISR form; not needed here
    return static_cast<uint32_t>(uxQueueSpacesAvailable(q));
}

osStatus_t osMessageQueueDelete(osMessageQueueId_t mq_id) {
    if (inIsr()) return osErrorISR;
    if (mq_id == nullptr) return osErrorParameter;
    vQueueDelete(static_cast<QueueHandle_t>(mq_id));
    return osOK;
}

// ---- timers ----------------------------------------------------------------
// The callback runs in FreeRTOS's timer task (CONFIG_FREERTOS_TIMER_TASK_
// PRIORITY, 1 by default on ESP-IDF), as CMSIS-FreeRTOS's do.

osTimerId_t osTimerNew(osTimerFunc_t func, osTimerType_t type, void* argument, const osTimerAttr_t* attr) {
    if (inIsr() || func == nullptr) return nullptr;
    if (attr != nullptr && attr->cb_mem != nullptr) return nullptr;
    TimerCallback* cb = new (std::nothrow) TimerCallback{func, argument};
    if (cb == nullptr) return nullptr;
    const char* name = (attr != nullptr && attr->name != nullptr) ? attr->name : "cmsis";
    // The period is a placeholder: osTimerStart() sets the real one.
    TimerHandle_t t = xTimerCreate(name, 1, type == osTimerPeriodic ? pdTRUE : pdFALSE, cb, timerTrampoline);
    if (t == nullptr) {
        delete cb;
        return nullptr;
    }
    return static_cast<osTimerId_t>(t);
}

// Changing the period also starts it (FreeRTOS's xTimerChangePeriod), and
// restarts one that is running, as CMSIS's osTimerStart does.
osStatus_t osTimerStart(osTimerId_t timer_id, uint32_t ticks) {
    if (inIsr()) return osErrorISR;
    TimerHandle_t t = static_cast<TimerHandle_t>(timer_id);
    if (t == nullptr || ticks == 0) return osErrorParameter;
    return xTimerChangePeriod(t, ticks, 0) == pdPASS ? osOK : osErrorResource;
}

osStatus_t osTimerStop(osTimerId_t timer_id) {
    if (inIsr()) return osErrorISR;
    TimerHandle_t t = static_cast<TimerHandle_t>(timer_id);
    if (t == nullptr) return osErrorParameter;
    if (xTimerIsTimerActive(t) == pdFALSE) return osErrorResource;
    return xTimerStop(t, 0) == pdPASS ? osOK : osErrorResource;
}

uint32_t osTimerIsRunning(osTimerId_t timer_id) {
    TimerHandle_t t = static_cast<TimerHandle_t>(timer_id);
    if (t == nullptr || inIsr()) return 0;
    return xTimerIsTimerActive(t) != pdFALSE ? 1u : 0u;
}

// The callback's record is freed with it, as in CMSIS-FreeRTOS; delete a
// timer only once its callback can no longer be running.
osStatus_t osTimerDelete(osTimerId_t timer_id) {
    if (inIsr()) return osErrorISR;
    TimerHandle_t t = static_cast<TimerHandle_t>(timer_id);
    if (t == nullptr) return osErrorParameter;
    TimerCallback* cb = static_cast<TimerCallback*>(pvTimerGetTimerID(t));
    if (xTimerDelete(t, 0) != pdPASS) return osErrorResource;
    delete cb;
    return osOK;
}
