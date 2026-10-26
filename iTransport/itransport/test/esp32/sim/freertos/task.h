#pragma once
#include "freertos/FreeRTOS.h"
inline BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack, void* param,
                              UBaseType_t prio, TaskHandle_t* handle) {
    if (simRtos().failTaskCreate) return pdFALSE;
    simRtos().tasks.push_back({fn, name, stack, param, prio});
    if (handle) *handle = &simRtos().tasks.back();
    return pdPASS;
}
inline TaskHandle_t xTaskGetCurrentTaskHandle() { return simRtos().current; }
inline BaseType_t xTaskNotifyGiveIndexed(TaskHandle_t t, UBaseType_t index) {
    ++static_cast<SimNotify*>(t)->value[index];
    return pdPASS;
}
// Never waits (one thread): returns what is there, as the real call
// would after its wait.
inline uint32_t ulTaskNotifyTakeIndexed(UBaseType_t index, BaseType_t clear, TickType_t wait) {
    simRtos().notifyTakes.push_back({static_cast<unsigned>(index), wait});
    uint32_t& v = static_cast<SimNotify*>(xTaskGetCurrentTaskHandle())->value[index];
    const uint32_t was = v;
    if (v) v = clear ? 0 : v - 1;
    return was;
}
