#pragma once
// A single threaded stand-in for the CMSIS-RTOS2 calls FreeRtosTransport
// makes, defined against ARM's real cmsis_os2.h (hw/esp32/inc), for
// EspIdfI2CTransport's host test. Include it in one file only. The shim
// itself (EspIdfCmsisOs2.cpp) is tested against FreeRTOS's own kernel in
// esp32_cmsis_os2_test. When a thread waits for its flags, whileWaiting
// runs first: the bus worker's turn.
#include <cstdint>
#include <functional>
#include <map>
#include "cmsis_os2.h"

struct SimCmsis {
    osThreadId_t current = reinterpret_cast<osThreadId_t>(1);
    std::map<osThreadId_t, uint32_t> flags;
    std::map<osMutexId_t, bool> held;
    int waits = 0;
    std::function<void()> whileWaiting;
    void reset() { *this = SimCmsis(); }
};
inline SimCmsis& simCmsis() { static SimCmsis s; return s; }

osThreadId_t osThreadGetId(void) { return simCmsis().current; }
osStatus_t osMutexAcquire(osMutexId_t m, uint32_t) {
    if (m == nullptr) return osErrorParameter;
    if (simCmsis().held[m]) return osErrorTimeout;
    simCmsis().held[m] = true;
    return osOK;
}
osStatus_t osMutexRelease(osMutexId_t m) {
    if (!simCmsis().held[m]) return osErrorResource;
    simCmsis().held[m] = false;
    return osOK;
}
uint32_t osThreadFlagsSet(osThreadId_t t, uint32_t f) { return simCmsis().flags[t] |= f; }
uint32_t osThreadFlagsWait(uint32_t f, uint32_t, uint32_t) {
    ++simCmsis().waits;
    if (simCmsis().whileWaiting) simCmsis().whileWaiting();
    uint32_t& mine = simCmsis().flags[simCmsis().current];
    const uint32_t got = mine & f;
    if (got == 0) return osFlagsErrorTimeout;
    mine &= ~f;
    return got;
}
