#pragma once
// ESP-IDF's include path (freertos/FreeRTOS.h) onto FreeRTOS's own
// kernel, with what ESP-IDF's port adds that EspIdfCmsisOs2.cpp uses:
// xPortInIsrContext(). The POSIX port has no interrupts, so a test thread
// says it is "in an interrupt" with SimIsr, and the shim then takes its
// FromISR paths, as it would in a real one.
#include <FreeRTOS.h>

inline bool& simInIsr() { static thread_local bool in = false; return in; }
inline BaseType_t xPortInIsrContext(void) { return simInIsr() ? pdTRUE : pdFALSE; }
// A call only a task may make, made "in an interrupt": on an ESP32 that
// is an assert (or worse), so here it stops the test with a message.
#include <stdio.h>
#include <stdlib.h>
inline void simTaskOnly(const char* what) {
    if (simInIsr()) {
        fprintf(stderr, "task-only call %s in an interrupt\n", what);
        abort();
    }
}
struct SimIsr {
    SimIsr() { simInIsr() = true; }
    ~SimIsr() { simInIsr() = false; }
};
