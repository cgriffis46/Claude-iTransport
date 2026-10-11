#pragma once
// Stand-in for ESP-IDF's esp_err.h: the few names EspIdfUartTransport
// uses (values as in ESP-IDF v5.3.2's esp_err.h).
typedef int esp_err_t;
#define ESP_OK          0
#define ESP_FAIL        (-1)
#define ESP_ERR_NO_MEM      0x101
#define ESP_ERR_INVALID_ARG 0x102
