#pragma once
// Stand-in for ESP-IDF v5.3.2's esp_event.h (see SimEsp32Wifi.h).
#include <cstdint>
#include "esp_err.h"
#include "SimEsp32Wifi.h"
typedef const char* esp_event_base_t;
typedef void (*esp_event_handler_t)(void* arg, esp_event_base_t base, int32_t id, void* data);
typedef void* esp_event_handler_instance_t;
#define ESP_EVENT_ANY_ID -1
static const esp_event_base_t WIFI_EVENT = "WIFI_EVENT";
static const esp_event_base_t IP_EVENT = "IP_EVENT";
inline esp_err_t esp_event_loop_create_default(void) {
    if (simEsp().loopCreated) return ESP_ERR_INVALID_STATE;
    simEsp().loopCreated = true;
    return ESP_OK;
}
inline esp_err_t esp_event_handler_instance_register(esp_event_base_t base, int32_t id, esp_event_handler_t fn, void* arg,
                                                     esp_event_handler_instance_t*) {
    simEsp().handlers.push_back({base, id, fn, arg});
    return ESP_OK;
}
