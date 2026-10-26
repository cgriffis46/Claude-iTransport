#pragma once
// Stand-in for ESP-IDF's FreeRTOS: a single-threaded record of what was
// asked for. Tasks are created but never run; the test calls the
// transport's pump functions instead.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <vector>
typedef uint32_t      TickType_t;
typedef long          BaseType_t;
typedef unsigned long UBaseType_t;
#define pdTRUE   1
#define pdFALSE  0
#define pdPASS   1
#define portMAX_DELAY 0xFFFFFFFFu
// The application's sdkconfig sets this for EspIdfBusTransport (slot 1).
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 2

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

// A mutex: who holds it. Taking one that is held fails at once (one
// thread: nobody could give it back while we waited), and the wait asked
// for is recorded.
struct SimMutex {
    bool  taken = false;
    void* holder = nullptr;
};
typedef SimMutex* SemaphoreHandle_t;
struct StaticSemaphore_t { SimMutex m; };

// A task's notification slots (configTASK_NOTIFICATION_ARRAY_ENTRIES).
struct SimNotify {
    uint32_t value[configTASK_NOTIFICATION_ARRAY_ENTRIES] = {0};
};

struct SimRtos {
    std::vector<SimTask>    tasks;
    std::vector<SimQueue*>  queues;
    bool                    failTaskCreate = false;
    bool                    failQueueCreate = false;
    std::vector<TickType_t> sendWaits;      // what each xQueueSend was willing to wait
    // The task the code under test runs as; tests change it to act as
    // another task. Notifications given to each task handle.
    SimNotify               mainTask, otherTask;
    SimNotify*              current = &mainTask;
    std::vector<TickType_t> mutexWaits;     // what each xSemaphoreTake was willing to wait
    struct Take { unsigned index; TickType_t wait; };
    std::vector<Take>       notifyTakes;    // each ulTaskNotifyTakeIndexed
    void reset() {
        for (SimQueue* q : queues) delete q;
        *this = SimRtos();
        current = &mainTask;    // not the temporary's
    }
};
inline SimRtos& simRtos() { static SimRtos s; return s; }
