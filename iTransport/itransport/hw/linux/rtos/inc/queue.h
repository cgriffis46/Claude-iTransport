// FreeRTOS queues on Linux: copies of fixed-size items in a ring allocated
// once, as FreeRTOS's. Semaphores and mutexes (semphr.h) are queues too.
#pragma once

#include "FreeRTOS.h"
#include "task.h"   // as FreeRTOS's queue.h

#ifdef __cplusplus
extern "C" {
#endif

struct QueueDefinition;
typedef struct QueueDefinition* QueueHandle_t;

QueueHandle_t xQueueCreate(UBaseType_t length, UBaseType_t itemSize);
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueReset(QueueHandle_t q);   // empties it; wakes senders

BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t ticks);   // to the back
BaseType_t xQueueSendToBack(QueueHandle_t q, const void* item, TickType_t ticks);
BaseType_t xQueueSendToFront(QueueHandle_t q, const void* item, TickType_t ticks);
BaseType_t xQueueOverwrite(QueueHandle_t q, const void* item);   // a queue of one only
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void* item, BaseType_t* woken);
BaseType_t xQueueSendToBackFromISR(QueueHandle_t q, const void* item, BaseType_t* woken);
BaseType_t xQueueSendToFrontFromISR(QueueHandle_t q, const void* item, BaseType_t* woken);
BaseType_t xQueueOverwriteFromISR(QueueHandle_t q, const void* item, BaseType_t* woken);

BaseType_t xQueueReceive(QueueHandle_t q, void* out, TickType_t ticks);
BaseType_t xQueuePeek(QueueHandle_t q, void* out, TickType_t ticks);
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void* out, BaseType_t* woken);

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t q);
UBaseType_t uxQueueMessagesWaitingFromISR(QueueHandle_t q);
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t q);

#ifdef __cplusplus
}
#endif
