#pragma once
// Stand-in for ESP-IDF's FreeRTOS mutexes, single threaded: a take that
// would block fails at once, and the counts show that every take was
// given back.
#include "freertos/FreeRTOS.h"
struct SimMutex {
    bool held = false;
    int  takes = 0;
    int  gives = 0;
};
typedef SimMutex* SemaphoreHandle_t;
struct SimMutexes {
    std::vector<SimMutex*> all;
    bool failCreate = false;
    void reset() { for (SimMutex* m : all) delete m; *this = SimMutexes(); }
};
inline SimMutexes& simMutexes() { static SimMutexes s; return s; }
inline SemaphoreHandle_t xSemaphoreCreateMutex() {
    if (simMutexes().failCreate) return nullptr;
    SimMutex* m = new SimMutex;
    simMutexes().all.push_back(m);
    return m;
}
inline BaseType_t xSemaphoreTake(SemaphoreHandle_t m, TickType_t) {
    if (m->held) return pdFALSE;
    m->held = true;
    ++m->takes;
    return pdTRUE;
}
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t m) {
    if (!m->held) return pdFALSE;
    m->held = false;
    ++m->gives;
    return pdTRUE;
}
