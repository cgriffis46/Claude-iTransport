#pragma once
#include "freertos/FreeRTOS.h"
inline QueueHandle_t xQueueCreate(UBaseType_t depth, UBaseType_t itemSize) {
    if (simRtos().failQueueCreate) return nullptr;
    SimQueue* q = new SimQueue;
    q->depth = depth;
    q->itemSize = itemSize;
    simRtos().queues.push_back(q);
    return q;
}
inline void vQueueDelete(QueueHandle_t q) {
    std::vector<SimQueue*>& qs = simRtos().queues;
    for (size_t i = 0; i < qs.size(); ++i)
        if (qs[i] == q) { qs.erase(qs.begin() + static_cast<long>(i)); break; }
    delete q;
}
inline BaseType_t xQueueSend(QueueHandle_t q, const void* item, TickType_t wait) {
    simRtos().sendWaits.push_back(wait);
    if (q->items.size() >= q->depth) return pdFALSE;
    const uint8_t* p = static_cast<const uint8_t*>(item);
    q->items.push_back(std::vector<uint8_t>(p, p + q->itemSize));
    return pdTRUE;
}
inline BaseType_t xQueueReceive(QueueHandle_t q, void* item, TickType_t) {
    if (q->items.empty()) return pdFALSE;
    std::memcpy(item, q->items.front().data(), q->itemSize);
    q->items.pop_front();
    return pdTRUE;
}
