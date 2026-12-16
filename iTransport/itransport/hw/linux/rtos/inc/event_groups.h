// FreeRTOS event groups on Linux, 24 bits as on a 32-bit MCU. As in
// FreeRTOS, a set wakes every waiter it satisfies and only then clears the
// bits those waiters asked to clear (so two tasks waiting with clear-on-exit
// for the same bit both wake); a wait returns the bits as they were when it
// was satisfied, before any clear, or as they are at the timeout.
#pragma once

#include "FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef TickType_t EventBits_t;
struct EventGroupDef_t;
typedef struct EventGroupDef_t* EventGroupHandle_t;

EventGroupHandle_t xEventGroupCreate(void);
void vEventGroupDelete(EventGroupHandle_t g);
EventBits_t xEventGroupSetBits(EventGroupHandle_t g, EventBits_t bits);
BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t g, EventBits_t bits, BaseType_t* woken);
EventBits_t xEventGroupClearBits(EventGroupHandle_t g, EventBits_t bits);   // the bits before
BaseType_t xEventGroupClearBitsFromISR(EventGroupHandle_t g, EventBits_t bits);
EventBits_t xEventGroupGetBits(EventGroupHandle_t g);
EventBits_t xEventGroupGetBitsFromISR(EventGroupHandle_t g);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t g, EventBits_t want, BaseType_t clearOnExit,
                                BaseType_t waitForAll, TickType_t ticks);

#ifdef __cplusplus
}
#endif
