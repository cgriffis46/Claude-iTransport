#pragma once
// Stand-in for ESP-IDF v5.3.2's esp_err.h: the codes the Wi-Fi and NVS
// glue use, values as ESP-IDF defines them.
#include <cstdint>
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_INVALID_SIZE 0x104
#define ESP_ERR_NOT_FOUND 0x105
inline const char* esp_err_to_name(esp_err_t) { return "err"; }
