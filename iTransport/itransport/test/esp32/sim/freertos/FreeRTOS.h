#pragma once
// Stand-in for ESP-IDF's FreeRTOS: a single-threaded record of what was
// asked for. Tasks are created but never run; the test calls the
// transport's pump functions instead.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <string>
#include <vector>
typedef uint32_t      TickType_t;
typedef long          BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE   1
#define pdFALSE  0
#define pdPASS   1
#define portMAX_DELAY 0xFFFFFFFFu
// CONFIG_FREERTOS_HZ, as an application running the drivers sets it.
#define configTICK_RATE_HZ 1000

typedef void (*TaskFunction_t)(void*);
typedef void* TaskHandle_t;

struct SimQueue {
    size_t itemSize = 0;
    size_t depth = 0;
    std::deque<std::vector<uint8_t>> items;
};
typedef SimQueue* QueueHandle_t;

struct SimTask {
    TaskFunction_t fn;
    std::string    name;
    uint32_t       stack;
    void*          param;
    UBaseType_t    priority;
};

struct SimRtos {
    std::vector<SimTask>    tasks;
    std::vector<SimQueue*>  queues;
    bool                    failTaskCreate = false;
    bool                    failQueueCreate = false;
    std::vector<TickType_t> sendWaits;      // what each xQueueSend was willing to wait
    TickType_t              ticks = 0;      // xTaskGetTickCount(); tests move it on
    // Called inside xTaskCreate() with the new task's parameter, as a task of
    // higher priority than its creator runs before xTaskCreate() returns.
    std::function<void(void*)> onTaskCreate;
    void reset() { for (SimQueue* q : queues) delete q; *this = SimRtos(); }
};
inline SimRtos& simRtos() { static SimRtos s; return s; }
