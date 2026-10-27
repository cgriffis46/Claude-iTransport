#pragma once
// Stand-in for ESP-IDF v5.3.2's esp_timer.h (see SimEsp32Wifi.h).
#include <cstdint>
#include "esp_err.h"
#include "SimEsp32Wifi.h"
typedef struct SimTimerHandle* esp_timer_handle_t;
typedef void (*esp_timer_cb_t)(void* arg);
typedef enum { ESP_TIMER_TASK, ESP_TIMER_ISR, ESP_TIMER_MAX } esp_timer_dispatch_t;
typedef struct {
    esp_timer_cb_t callback;
    void* arg;
    esp_timer_dispatch_t dispatch_method;
    const char* name;
    bool skip_unhandled_events;
} esp_timer_create_args_t;
inline esp_err_t esp_timer_create(const esp_timer_create_args_t* a, esp_timer_handle_t* out) {
    simEsp().timers.push_back({a->callback, a->arg, false, 0, a->name ? a->name : ""});
    *out = reinterpret_cast<esp_timer_handle_t>(simEsp().timers.size());   // 1-based index
    return ESP_OK;
}
inline SimEsp32::Timer& simTimer(esp_timer_handle_t h) { return simEsp().timers[reinterpret_cast<size_t>(h) - 1]; }
inline esp_err_t esp_timer_start_once(esp_timer_handle_t h, uint64_t us) {
    SimEsp32::Timer& t = simTimer(h);
    if (t.armed) return ESP_ERR_INVALID_STATE;
    t.armed = true;
    t.at = simEsp().nowUs + us;
    return ESP_OK;
}
inline esp_err_t esp_timer_stop(esp_timer_handle_t h) {
    SimEsp32::Timer& t = simTimer(h);
    if (!t.armed) return ESP_ERR_INVALID_STATE;
    t.armed = false;
    return ESP_OK;
}
