#pragma once
// ESP-IDF's include path (freertos/queue.h) onto the kernel's own, with the
// task-only queue calls refusing to run "in an interrupt" (SimIsr).
#include "freertos/FreeRTOS.h"
#include <queue.h>
#undef xQueueSendToBack
#define xQueueSendToBack(q, b, t) \
    (simTaskOnly("xQueueSendToBack"), xQueueGenericSend((q), (b), (t), queueSEND_TO_BACK))
#define xQueueReceive(q, b, t) (simTaskOnly("xQueueReceive"), xQueueReceive((q), (b), (t)))
#define uxQueueMessagesWaiting(q) (simTaskOnly("uxQueueMessagesWaiting"), uxQueueMessagesWaiting(q))
