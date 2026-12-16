// FreeRTOS semaphores and mutexes on Linux. As in FreeRTOS a semaphore is
// a queue (SemaphoreHandle_t is a QueueHandle_t). A mutex records its
// holder: a give by anyone else fails, as FreeRTOS's assert would stop it.
// Priority inheritance: none (priorities are ignored).
#pragma once

#include "FreeRTOS.h"
#include "queue.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef QueueHandle_t SemaphoreHandle_t;

SemaphoreHandle_t xSemaphoreCreateMutex(void);           // starts given
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);  // starts given
SemaphoreHandle_t xSemaphoreCreateBinary(void);          // starts taken
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t initial);
void vSemaphoreDelete(SemaphoreHandle_t s);

BaseType_t xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t xSemaphoreGive(SemaphoreHandle_t s);
BaseType_t xSemaphoreTakeRecursive(SemaphoreHandle_t s, TickType_t ticks);
BaseType_t xSemaphoreGiveRecursive(SemaphoreHandle_t s);
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t s, BaseType_t* woken);
BaseType_t xSemaphoreTakeFromISR(SemaphoreHandle_t s, BaseType_t* woken);
UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t s);
TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t s);

#ifdef __cplusplus
}
#endif
