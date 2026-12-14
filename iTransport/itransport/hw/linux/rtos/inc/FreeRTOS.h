// FreeRTOS's API on Linux (pthreads): the part of it this codebase calls,
// so the hw/freertos classes (xNetInterface, xHttpServer, xMqttClient,
// xdavis, xRainLogger...) run unchanged on a Raspberry Pi or any Linux
// box. Not FreeRTOS's kernel: each task is a pthread, each object has its
// own mutex and condition variable, and Linux schedules them on every core.
//
// What follows FreeRTOS (V10.5.1's source, the version the MCUs build) and
// what doesn't is in hw/linux/rtos/README.md. In short:
//   - a tick is 1 ms of CLOCK_MONOTONIC, TickType_t 32 bits (wraps after
//     49.7 days, as on an MCU at 1 kHz);
//   - priorities are accepted and ignored (SCHED_OTHER);
//   - "FromISR" calls are the non-blocking calls, from any thread;
//   - taskENTER_CRITICAL() is one recursive mutex for the whole process:
//     it keeps out other critical sections, not other threads;
//   - stacks: a task's stack in words is a hint (see LinuxRtos.h's
//     stack policy); 64-bit code and glibc need more than an MCU.
//
// The task, queue, semaphore, stream and message buffer and event group
// calls are declared in their own headers, as in FreeRTOS: include the
// one you use (code that compiles here must compile on the MCU).
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t      TickType_t;
typedef long          BaseType_t;
typedef unsigned long UBaseType_t;
typedef uint32_t      StackType_t;   // as on a Cortex-M: stack depths are in 32-bit words

#define pdTRUE  ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define pdPASS  pdTRUE
#define pdFAIL  pdFALSE
#define errQUEUE_EMPTY ((BaseType_t)0)
#define errQUEUE_FULL  ((BaseType_t)0)

#define portMAX_DELAY        ((TickType_t)0xFFFFFFFFu)
#define configTICK_RATE_HZ   ((TickType_t)1000)
#define portTICK_PERIOD_MS   ((TickType_t)1000 / configTICK_RATE_HZ)
#define pdMS_TO_TICKS(ms)    ((TickType_t)(((uint64_t)(ms) * configTICK_RATE_HZ) / 1000u))
#define pdTICKS_TO_MS(t)     ((TickType_t)(((uint64_t)(t) * 1000u) / configTICK_RATE_HZ))

#define configSTACK_DEPTH_TYPE uint32_t
#define configMAX_PRIORITIES   56
#define configMINIMAL_STACK_SIZE ((configSTACK_DEPTH_TYPE)128)
#define configUSE_TIMERS       1
#define configUSE_MUTEXES      1
#define configUSE_RECURSIVE_MUTEXES 1
#define configUSE_COUNTING_SEMAPHORES 1
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define configSUPPORT_STATIC_ALLOCATION 0
#define configHEAP_CLEAR_MEMORY_ON_FREE 1   // vPortFree() zeroes the block, as V10.5.0+ can
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY 5   // only so code that names it compiles

// The FreeRTOS release whose behaviour this follows.
#define tskKERNEL_VERSION_NUMBER "V10.5.1-linux"
#define tskKERNEL_VERSION_MAJOR 10
#define tskKERNEL_VERSION_MINOR 5
#define tskKERNEL_VERSION_BUILD 1

// A failed configASSERT() prints the place and aborts, as an MCU's would
// stop in its assert hook.
void linuxrtos_assert_failed(const char* file, int line, const char* expr);
#define configASSERT(x) \
    do { if (!(x)) linuxrtos_assert_failed(__FILE__, __LINE__, #x); } while (0)

// Critical sections: one recursive mutex for the process.
void vPortEnterCritical(void);
void vPortExitCritical(void);
#define taskENTER_CRITICAL()          vPortEnterCritical()
#define taskEXIT_CRITICAL()           vPortExitCritical()
#define taskENTER_CRITICAL_FROM_ISR() (vPortEnterCritical(), (UBaseType_t)0)
#define taskEXIT_CRITICAL_FROM_ISR(x) ((void)(x), vPortExitCritical())
#define portENTER_CRITICAL()          vPortEnterCritical()
#define portEXIT_CRITICAL()           vPortExitCritical()
#define taskDISABLE_INTERRUPTS()      ((void)0)
#define taskENABLE_INTERRUPTS()       ((void)0)

void vPortYield(void);
#define taskYIELD()              vPortYield()
#define portYIELD()              vPortYield()
#define portYIELD_FROM_ISR(x)    ((void)(x))
#define portEND_SWITCHING_ISR(x) ((void)(x))

// The heap: malloc() behind a size limit (LinuxRtos.h's
// linuxrtos_set_heap_size(), 64 MiB unless set), so the free-heap figures
// mean what they mean on an MCU and a leak shows. Freed blocks are zeroed.
void*  pvPortMalloc(size_t bytes);
void   vPortFree(void* p);
size_t xPortGetFreeHeapSize(void);
size_t xPortGetMinimumEverFreeHeapSize(void);

#ifdef __cplusplus
}
#endif
