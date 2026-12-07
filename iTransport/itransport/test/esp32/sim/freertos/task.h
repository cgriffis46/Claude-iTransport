#pragma once
#include "freertos/FreeRTOS.h"
inline BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint32_t stack, void* param,
                              UBaseType_t prio, TaskHandle_t* handle) {
    if (simRtos().failTaskCreate) return pdFALSE;
    simRtos().tasks.push_back({fn, name, stack, param, prio});
    if (handle) *handle = &simRtos().tasks.back();
    if (simRtos().onTaskCreate) simRtos().onTaskCreate(param);
    return pdPASS;
}
inline TickType_t xTaskGetTickCount() { return simRtos().ticks; }
