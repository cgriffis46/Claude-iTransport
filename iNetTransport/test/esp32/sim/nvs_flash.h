#pragma once
// Stand-in for ESP-IDF v5.3.2's nvs_flash.h (see SimEsp32Wifi.h).
#include "nvs.h"
inline esp_err_t nvs_flash_init(void) {
    SimEsp32& s = simEsp();
    const esp_err_t r = s.nvsInitResult;
    s.nvsInitResult = ESP_OK;               // after an erase, it works
    if (r == ESP_OK) s.nvsInit = true;
    return r;
}
inline esp_err_t nvs_flash_erase(void) {
    ++simEsp().nvsErases;
    simEsp().blobs.clear();
    simEsp().strings.clear();
    return ESP_OK;
}
