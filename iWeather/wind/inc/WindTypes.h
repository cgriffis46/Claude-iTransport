#pragma once
// What every wind sensor in iWeather/wind shares: a status, a reading
// with its time and status, and angle helpers. Platform-free.
//
// Directions are meteorological: where the wind comes FROM, degrees
// clockwise from true north, [0, 360). A vane points into the wind, so
// its nose angle is that direction.
#include <math.h>
#include <stdint.h>

namespace wind {

enum class Status : uint8_t {
    Ok = 0,
    NotReady,          // no reading yet
    Stale,             // the device answers but its data has stopped changing
    Timeout,           // the device doesn't answer
    CommError,         // CRC, framing or protocol errors
    SensorFault,       // the device reports a fault (no magnet, no AS5600)
    OutOfRange,        // an analog value outside its band (open or short)
    Calm,              // averaged speed under the calm threshold: no direction
    InsufficientData,  // too few valid samples in the averaging window
};

// A value with its time and status. After a fault, value keeps the last
// good one ("last known"); check status before using it.
struct Reading {
    float value = NAN;      // NAN until the first good reading
    uint32_t atMs = 0;      // when it was last updated (good or not)
    Status status = Status::NotReady;

    bool ok() const { return status == Status::Ok; }
    bool fresh(uint32_t nowMs, uint32_t maxAgeMs) const {
        return ok() && static_cast<uint32_t>(nowMs - atMs) <= maxAgeMs;
    }
};

namespace angle {
constexpr float kPi = 3.14159265358979f;
constexpr float kDegToRad = kPi / 180.0f;
constexpr float kRadToDeg = 180.0f / kPi;

// Any angle into [0, 360).
inline float wrap360(float deg) {
    deg = fmodf(deg, 360.0f);
    if (deg < 0.0f) deg += 360.0f;
    if (deg >= 360.0f) deg -= 360.0f;  // fmod of a tiny negative can round to 360
    return deg;
}

// The smallest signed difference a - b, in (-180, 180].
inline float diff(float a, float b) {
    const float d = wrap360(a - b);
    return d > 180.0f ? d - 360.0f : d;
}
}  // namespace angle

}  // namespace wind
