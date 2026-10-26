// Single threaded stand-in for the FreeRTOS calls xBNO085 makes, for the
// host test: a stream buffer and a queue that never block (nothing else
// could fill or empty them while one waited), and a task that is only
// recorded, never run. task.h, queue.h and stream_buffer.h include this.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>

typedef uint32_t TickType_t;
typedef long BaseType_t;
typedef unsigned long UBaseType_t;
typedef void (*TaskFunction_t)(void*);

#define pdTRUE  ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define pdPASS  pdTRUE
#define pdFAIL  pdFALSE
#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)

namespace stubrtos {
struct Task { TaskFunction_t fn; const char* name; uint16_t stack; void* arg; UBaseType_t prio; };
inline Task& task() { static Task t = {nullptr, nullptr, 0, nullptr, 0}; return t; }
inline int& yields() { static int n = 0; return n; }      // portYIELD_FROM_ISR(pdTRUE) calls
inline int& liveObjects() { static int n = 0; return n; } // created and not yet deleted
} // namespace stubrtos

#define portYIELD_FROM_ISR(x) do { if (x) ++stubrtos::yields(); } while (0)

typedef stubrtos::Task* TaskHandle_t;
inline BaseType_t xTaskCreate(TaskFunction_t fn, const char* name, uint16_t stack, void* arg,
                              UBaseType_t prio, TaskHandle_t* out) {
    stubrtos::Task& t = stubrtos::task();
    t.fn = fn; t.name = name; t.stack = stack; t.arg = arg; t.prio = prio;
    if (out) *out = &t;
    return pdPASS;
}

struct StubQueue { size_t item, depth; std::deque<std::vector<uint8_t>> q; };
typedef StubQueue* QueueHandle_t;
inline QueueHandle_t xQueueCreate(UBaseType_t depth, UBaseType_t item) {
    ++stubrtos::liveObjects();
    return new StubQueue{item, depth, {}};
}
inline void vQueueDelete(QueueHandle_t h) { --stubrtos::liveObjects(); delete h; }
inline BaseType_t xQueueSend(QueueHandle_t h, const void* item, TickType_t) {
    if (h->q.size() >= h->depth) return pdFAIL;
    const uint8_t* p = static_cast<const uint8_t*>(item);
    h->q.emplace_back(p, p + h->item);
    return pdPASS;
}
inline BaseType_t xQueueReceive(QueueHandle_t h, void* out, TickType_t) {
    if (h->q.empty()) return pdFAIL;
    std::memcpy(out, h->q.front().data(), h->item);
    h->q.pop_front();
    return pdPASS;
}

struct StubStream { size_t size; std::deque<uint8_t> b; };
typedef StubStream* StreamBufferHandle_t;
inline StreamBufferHandle_t xStreamBufferCreate(size_t size, size_t) {
    ++stubrtos::liveObjects();
    return new StubStream{size, {}};
}
inline void vStreamBufferDelete(StreamBufferHandle_t s) { --stubrtos::liveObjects(); delete s; }
inline size_t xStreamBufferSendFromISR(StreamBufferHandle_t s, const void* data, size_t n, BaseType_t* woken) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t k = 0;
    while (k < n && s->b.size() < s->size) s->b.push_back(p[k++]);
    if (woken && k) *woken = pdTRUE;    // as if a reader were waiting
    return k;
}
inline size_t xStreamBufferReceive(StreamBufferHandle_t s, void* out, size_t n, TickType_t) {
    size_t k = 0;
    uint8_t* p = static_cast<uint8_t*>(out);
    while (k < n && !s->b.empty()) { p[k++] = s->b.front(); s->b.pop_front(); }
    return k;
}
