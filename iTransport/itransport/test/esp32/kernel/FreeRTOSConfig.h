#pragma once
// FreeRTOS on its POSIX port, set up like ESP-IDF's for what
// EspIdfCmsisOs2.cpp relies on: 1 kHz ticks (CONFIG_FREERTOS_HZ=1000),
// 25 priorities, mutexes and recursive mutexes, software timers, and two
// task notification entries (CONFIG_FREERTOS_TASK_NOTIFICATION_ARRAY_ENTRIES).
#include <stdlib.h>
#define configUSE_PREEMPTION                    1
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            0
#define configTICK_RATE_HZ                      1000
#define configMAX_PRIORITIES                    25
#define configMINIMAL_STACK_SIZE                4096   // words: over PTHREAD_STACK_MIN
#define configMAX_TASK_NAME_LEN                 16
#define configSTACK_DEPTH_TYPE                  uint32_t   // as ESP-IDF's
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   2
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#define configTOTAL_HEAP_SIZE                   ((size_t)(1024 * 1024))
#define configCHECK_FOR_STACK_OVERFLOW          0
#define configUSE_TRACE_FACILITY                0
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TIMERS                        1
#define configTIMER_TASK_PRIORITY               1
#define configTIMER_QUEUE_LENGTH                10
#define configTIMER_TASK_STACK_DEPTH            (configMINIMAL_STACK_SIZE * 2)
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xSemaphoreGetMutexHolder        1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_xTaskDelayUntil                 1
#include <stdio.h>
#define configASSERT(x) do { if (!(x)) { fprintf(stderr, "configASSERT %s:%d\n", __FILE__, __LINE__); abort(); } } while (0)
