#pragma once
// The ESP-IDF side of DebugLog.h: the clock is esp_timer's microseconds
// over 1000 (callable from an interrupt), the lock a spinlock taken with
// portENTER_CRITICAL_SAFE (from a task or an interrupt, on either core;
// it nests), and the debug pins are gpio_set_level() on any free GPIOs.
//
//     static const int pins[] = {4, 5, 6, 7};    // DbgPin order, -1 for none
//     EspIdfDebugPort::setPins(pins, 4);         // sets them up as outputs
//     static EspIdfUartTransport debugUart(cfg); // UART1 at 921600, say
//     debugUart.begin();
//     dbg::begin(&debugUart, EspIdfDebugPort::port());
//     ... then dbg::poll() from a low priority task.
//
// poll() hands the UART up to 128 bytes at a time, which
// EspIdfUartTransport takes (its kMaxWrite).
//
// Uses ESP-IDF's esp_timer, FreeRTOS's port spinlock and the GPIO driver.

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "DebugLog.h"

class EspIdfDebugPort {
public:
    // pins[i] is DbgPin i (see DebugLog.h); ids past n, and -1, are
    // ignored. Each pin is made an output, low. The array must outlive the
    // logger (a static const one).
    static void setPins(const int* pins, uint8_t n) {
        for (uint8_t i = 0; i < n; ++i) {
            if (pins[i] < 0) continue;
            gpio_reset_pin(static_cast<gpio_num_t>(pins[i]));
            gpio_set_direction(static_cast<gpio_num_t>(pins[i]), GPIO_MODE_OUTPUT);
            gpio_set_level(static_cast<gpio_num_t>(pins[i]), 0);
        }
        pins_() = pins;
        count_() = n;
    }

    static dbg::Port port() {
        dbg::Port p;
        p.nowMs = &nowMs;
        p.lock = &lock;
        p.unlock = &unlock;
        p.pin = &pin;
        return p;
    }

private:
    static uint32_t nowMs() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }
    static uint32_t lock() {
        portENTER_CRITICAL_SAFE(&mux_());
        return 0;
    }
    static void unlock(uint32_t) { portEXIT_CRITICAL_SAFE(&mux_()); }
    static void pin(uint8_t id, bool level) {
        if (pins_() == nullptr || id >= count_() || pins_()[id] < 0) return;
        gpio_set_level(static_cast<gpio_num_t>(pins_()[id]), level ? 1 : 0);
    }

    // Function-local statics: a header-only class with no .cpp to put them in.
    static portMUX_TYPE& mux_() { static portMUX_TYPE m = portMUX_INITIALIZER_UNLOCKED; return m; }
    static const int*& pins_() { static const int* p = nullptr; return p; }
    static uint8_t& count_() { static uint8_t n = 0; return n; }
};
