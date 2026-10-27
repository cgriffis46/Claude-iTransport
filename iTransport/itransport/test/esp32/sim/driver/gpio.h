#pragma once
// Stand-in for ESP-IDF's driver/gpio.h (v5.3.2): gpio_set_direction(),
// recorded in the order called (EspIdfOneWireTransport must make the TX pin
// open drain before uart_set_pin()).
#include <vector>
#include "esp_err.h"
typedef int gpio_num_t;
typedef enum {
    GPIO_MODE_DISABLE = 0, GPIO_MODE_INPUT = 1, GPIO_MODE_OUTPUT = 2,
    GPIO_MODE_OUTPUT_OD = 6, GPIO_MODE_INPUT_OUTPUT_OD = 7, GPIO_MODE_INPUT_OUTPUT = 3
} gpio_mode_t;
struct SimGpio {
    struct Call { gpio_num_t pin; gpio_mode_t mode; };
    std::vector<Call> directions;
    esp_err_t failDirection = 0;
    void reset() { *this = SimGpio(); }
};
inline SimGpio& simGpio() { static SimGpio s; return s; }
inline esp_err_t gpio_set_direction(gpio_num_t pin, gpio_mode_t mode) {
    if (simGpio().failDirection != 0) return simGpio().failDirection;
    simGpio().directions.push_back({pin, mode});
    return 0;
}
