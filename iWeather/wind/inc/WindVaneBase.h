#pragma once
// What every vane that measures an angle shares: the latest reading and
// the mounting calibration, so each kind applies it the same way. A
// derived class implements main() and reports through publish() and
// publishFault().
#include "iWind.h"

namespace wind {

class WindVaneBase : public iWindVane {
public:
    struct Calibration {
        // Added after the sensor's angle: set so that the reading is 0
        // with the nose pointing at true north.
        float northOffsetDeg = 0.0f;
        // The sensor counts counter-clockwise seen from above. The vane in
        // Claude-WX hangs upside down with the AS5600 facing down at the
        // magnet, so it probably needs this (or the chip's DIR pin high):
        // the AS5600 counts clockwise seen from its top with DIR low
        // (general knowledge, check on the bench).
        bool reversed = false;
    };

    void setCalibration(const Calibration& c) { cal_ = c; }
    const Calibration& calibration() const { return cal_; }

    Reading direction() const final { return reading_; }

protected:
    // sensorDeg: the angle as the sensor reports it, any range.
    void publish(float sensorDeg, uint32_t nowMs) {
        const float d = (cal_.reversed ? -sensorDeg : sensorDeg) + cal_.northOffsetDeg;
        reading_.value = angle::wrap360(d);
        reading_.atMs = nowMs;
        reading_.status = Status::Ok;
    }
    // Keeps the last good value; only the status and time change.
    void publishFault(Status s, uint32_t nowMs) {
        reading_.status = s;
        reading_.atMs = nowMs;
    }

private:
    Calibration cal_{};
    Reading reading_{};
};

}  // namespace wind
