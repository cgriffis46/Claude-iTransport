// A CMSIS-RTOS2 stand-in for host tests, over test/stub/FreeRTOS.h's
// simulated FreeRTOS (std::thread, 1 ms ticks): only what the bring-up
// firmware's services.cpp uses. Threads are detached std::threads.
//
// osThreadExit() is a macro for "return": here a thread ends when its
// function returns. It works only as the last statement of a thread
// function, which is where services.cpp calls it.
#pragma once

#include <stdint.h>
#include <atomic>
#include <thread>
#include "FreeRTOS.h"
#include "semphr.h"

typedef enum { osOK = 0, osError = -1, osErrorTimeout = -2, osErrorResource = -3 } osStatus_t;
typedef enum { osPriorityNormal = 24, osPriorityAboveNormal = 32 } osPriority_t;
#define osWaitForever 0xFFFFFFFFu

typedef void* osThreadId_t;
typedef void (*osThreadFunc_t)(void*);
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

namespace simrtos {
inline std::atomic<int>& cmsisThreads() { static std::atomic<int> n{0}; return n; }   // running now
}

inline osThreadId_t osThreadNew(osThreadFunc_t fn, void* arg, const osThreadAttr_t*) {
    if (simrtos::failTaskCreate() > 0) { --simrtos::failTaskCreate(); return nullptr; }
    ++simrtos::cmsisThreads();
    std::thread([fn, arg] { fn(arg); --simrtos::cmsisThreads(); }).detach();
    static char id;
    return &id;
}
#define osThreadExit() return
inline osThreadId_t osThreadGetId() { static thread_local char me; return &me; }

// Stack high-water marks can't be measured on the PC: every thread reports
// stackSpace() bytes never used (bytes, as CMSIS-FreeRTOS reports them),
// set by the test.
namespace simrtos {
inline std::atomic<uint32_t>& stackSpace() { static std::atomic<uint32_t> n{600}; return n; }
}
inline uint32_t osThreadGetStackSpace(osThreadId_t) { return simrtos::stackSpace(); }

inline osStatus_t osDelay(uint32_t ticks) { vTaskDelay(ticks); return osOK; }
inline uint32_t osKernelGetTickCount() { return xTaskGetTickCount(); }

typedef SemaphoreHandle_t osSemaphoreId_t;
typedef struct { const char* name; } osSemaphoreAttr_t;
inline osSemaphoreId_t osSemaphoreNew(uint32_t max, uint32_t initial, const osSemaphoreAttr_t*) {
    return xSemaphoreCreateCounting(max, initial);
}
inline osStatus_t osSemaphoreAcquire(osSemaphoreId_t s, uint32_t timeout) {
    return xSemaphoreTake(s, timeout == osWaitForever ? portMAX_DELAY : timeout) == pdPASS ? osOK : osErrorTimeout;
}
inline osStatus_t osSemaphoreRelease(osSemaphoreId_t s) {
    return xSemaphoreGive(s) == pdPASS ? osOK : osErrorResource;
}
