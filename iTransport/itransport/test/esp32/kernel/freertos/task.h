#pragma once
// ESP-IDF's include path (freertos/task.h) onto the kernel's own, with the
// task-only notify calls refusing to run "in an interrupt" (SimIsr).
#include "freertos/FreeRTOS.h"
#include <task.h>
#undef xTaskNotifyIndexed
#define xTaskNotifyIndexed(t, i, v, a) \
    (simTaskOnly("xTaskNotifyIndexed"), xTaskGenericNotify((t), (i), (v), (a), NULL))
#undef xTaskNotifyAndQueryIndexed
#define xTaskNotifyAndQueryIndexed(t, i, v, a, p) \
    (simTaskOnly("xTaskNotifyAndQueryIndexed"), xTaskGenericNotify((t), (i), (v), (a), (p)))
#undef xTaskNotifyWaitIndexed
#define xTaskNotifyWaitIndexed(i, e, x, v, w) \
    (simTaskOnly("xTaskNotifyWaitIndexed"), xTaskGenericNotifyWait((i), (e), (x), (v), (w)))
