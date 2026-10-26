#pragma once
// Stand-in for ESP-IDF's freertos/semphr.h: mutexes, one thread.
#include "freertos/FreeRTOS.h"
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* storage) {
    storage->m = SimMutex();
    return &storage->m;
}
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t m, TickType_t wait) {
    simRtos().mutexWaits.push_back(wait);
    if (m == nullptr || m->taken) return pdFALSE;
    m->taken = true;
    m->holder = simRtos().current;
    return pdTRUE;
}
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t m) {
    if (m == nullptr || !m->taken) return pdFALSE;
    m->taken = false;
    m->holder = nullptr;
    return pdTRUE;
}
