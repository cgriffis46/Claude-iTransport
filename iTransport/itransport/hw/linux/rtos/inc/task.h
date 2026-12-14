// FreeRTOS tasks on Linux: each task a detached pthread. See FreeRTOS.h.
#pragma once

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

struct linuxrtos_thread;
typedef struct linuxrtos_thread* TaskHandle_t;   // the same object as a CMSIS osThreadId_t
typedef void (*TaskFunction_t)(void*);

#define tskIDLE_PRIORITY ((UBaseType_t)0U)

typedef enum { eNoAction = 0, eSetBits, eIncrement, eSetValueWithOverwrite, eSetValueWithoutOverwrite } eNotifyAction;
typedef enum { eRunning = 0, eReady, eBlocked, eSuspended, eDeleted, eInvalid } eTaskState;

// The stack depth is in words (StackType_t); the pthread gets at least that
// (scaled by the stack policy, LinuxRtos.h). Priority is ignored. Before
// vTaskStartScheduler() (or osKernelStart()) a task created after
// osKernelInitialize() waits for the start, as on an MCU; a program that
// never initialises the kernel runs its tasks at once. A task that returns
// from its function ends (FreeRTOS would assert): call vTaskDelete(NULL).
BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, configSTACK_DEPTH_TYPE depthWords,
                       void* arg, UBaseType_t priority, TaskHandle_t* created);
// NULL ends the calling task (pthread_exit: C++ destructors on its stack
// run). Another task ends at its next blocking call into this layer
// (delay, queue, semaphore, notification...): a thread can't be stopped
// safely anywhere else.
void vTaskDelete(TaskHandle_t task);

TaskHandle_t xTaskGetCurrentTaskHandle(void);
TickType_t xTaskGetTickCount(void);
TickType_t xTaskGetTickCountFromISR(void);
void vTaskDelay(TickType_t ticks);
// Wakes at *previous + increment; *previous moves on by increment (not to
// now), so a period doesn't drift. Returns pdFALSE when that was already
// past (no wait).
BaseType_t xTaskDelayUntil(TickType_t* previous, TickType_t increment);
#define vTaskDelayUntil(p, i) ((void)xTaskDelayUntil((p), (i)))

// Blocks the caller (usually main) until linuxrtos_request_stop(); then
// returns, so a service can shut down. FreeRTOS never returns from it.
void vTaskStartScheduler(void);
void vTaskEndScheduler(void);   // the same as linuxrtos_request_stop()

const char* pcTaskGetName(TaskHandle_t task);   // NULL: the caller's
// Words never used, from the pages of the stack never touched (whole pages:
// mincore()), as FreeRTOS's uxTaskGetStackHighWaterMark() counts words.
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);
UBaseType_t uxTaskPriorityGet(TaskHandle_t task);
void vTaskPrioritySet(TaskHandle_t task, UBaseType_t priority);   // remembered, no effect
eTaskState eTaskGetState(TaskHandle_t task);
UBaseType_t uxTaskGetNumberOfTasks(void);

void vTaskSuspendAll(void);       // the critical section's mutex: keeps out
BaseType_t xTaskResumeAll(void);  // other critical sections only

// Notifications (index 0 only).
uint32_t ulTaskNotifyTake(BaseType_t clearOnExit, TickType_t ticks);
BaseType_t xTaskNotifyGive(TaskHandle_t task);
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t* woken);
BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action);
BaseType_t xTaskNotifyFromISR(TaskHandle_t task, uint32_t value, eNotifyAction action, BaseType_t* woken);
BaseType_t xTaskNotifyAndQuery(TaskHandle_t task, uint32_t value, eNotifyAction action, uint32_t* previous);
BaseType_t xTaskNotifyWait(uint32_t clearOnEntry, uint32_t clearOnExit, uint32_t* value, TickType_t ticks);
BaseType_t xTaskNotifyStateClear(TaskHandle_t task);
uint32_t ulTaskNotifyValueClear(TaskHandle_t task, uint32_t bits);

#ifdef __cplusplus
}
#endif
