#pragma once
#include <cstdint>

// An analog input as a sensor driver sees it: the latest averaged
// voltage, when it was taken and from how many conversions. The seam
// between "how a voltage is sampled" (an ESP32's ADC by DMA,
// hw/esp32/EspIdfAdcScanner; an STM32's ADC; an external ADC chip) and
// "what it means" (a pH or EC probe, isensor/analog).
//
// read() never waits and never starts anything: the sampler runs on its
// own and publishes; read() returns the last value it published. Whether
// that value is recent enough is the caller's decision (compare atMs with
// its own clock: both are milliseconds from the same tick count).
// Callable from any thread.
struct AnalogSample {
    int32_t  milliVolts = 0;   // at the ADC pin, after the ADC's own calibration
    uint32_t atMs = 0;         // when the averaging window ended
    uint16_t samples = 0;      // conversions in the average
    bool     valid = false;    // false until the first window, and after a fault
};

class iAnalogInput {
public:
    virtual ~iAnalogInput() = default;
    virtual AnalogSample read() const = 0;
};
