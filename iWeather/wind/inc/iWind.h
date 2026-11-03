#pragma once
// Wind sensors as the application sees them. Whether a vane is the RS485
// AS5600 board, an analog output or a 10 minute vector mean is decided
// when it is built; displays, loggers and reports take an iWindVane& and
// can't tell.
//
// main(nowMs) is polled by the owner, never waits, and is never called
// from an interrupt. Getters are const, cheap and never wait.
#include "WindTypes.h"

namespace wind {

class iWindVane {
public:
    virtual ~iWindVane() = default;
    virtual void main(uint32_t nowMs) = 0;
    // The latest direction, with its time and status.
    virtual Reading direction() const = 0;
    // The latest direction in degrees, NAN unless it is Ok.
    float directionDeg() const {
        const Reading r = direction();
        return r.ok() ? r.value : NAN;
    }
};

class iAnemometer {
public:
    virtual ~iAnemometer() = default;
    virtual void main(uint32_t nowMs) = 0;
    // The latest wind speed in m/s, with its time and status.
    virtual Reading speed() const = 0;
    float speedMps() const {
        const Reading r = speed();
        return r.ok() ? r.value : NAN;
    }
};

}  // namespace wind
