#pragma once
#include <math.h>
#include <stdint.h>
#include "iAnalogInput.h"

namespace analog {

// A pH electrode behind an amplifier board (DFRobot's Gravity pH, Atlas
// Scientific's analog board and the like) read through an iAnalogInput.
// Board-independent: a two-point calibration in two buffers fits the
// line the board puts out, whatever its gain, offset and sign.
//
//   analog::PhProbe ph(*adc.addChannel(ADC_CHANNEL_4));
//   analog::PhCalibration cal;
//   analog::PhProbe::calibrate(1502.0f, 7.00f, 2030.0f, 4.00f, 22.5f, cal);   // mV in each buffer
//   ph.setCalibration(cal);
//   ...
//   ph.update(nowMs, waterC);        // each time a new average is due
//   float v = ph.ph();               // NAN: no calibration, stale or bad input
//
// Temperature: the electrode's slope follows the Nernst equation, in
// proportion to absolute temperature (59.16 mV/pH at 25 C; general
// knowledge). The calibration's slope is brought to 25 C, and each reading
// uses the slope at the water's temperature, pivoting on the pH 7 point
// (the isopotential point of a typical glass electrode; general knowledge).
// A temperature that is NAN uses 25 C, and compensated() says so. The
// buffer's own change of pH with temperature is not corrected: calibrate
// with the buffer's pH at its temperature (on its label).
//
// Never optimistically valid: NAN until calibrated, when the input isn't
// valid or is older than maxAgeMs, and when the result is outside
// -1..15 (a broken electrode or a disconnected board reads far outside).
struct PhCalibration {
    float mvAtPh7 = 0;          // the board's output at pH 7
    float mvPerPh25 = 0;        // its slope at 25 C (signed: depends on the board)
    bool  valid = false;
};

class PhProbe {
public:
    static constexpr float kKelvin = 273.15f;
    static constexpr float kRefC = 25.0f;

    explicit PhProbe(const iAnalogInput& input, uint32_t maxAgeMs = 2000)
        : input_(input), maxAgeMs_(maxAgeMs) {}

    // Two buffers, at least one pH apart, read at tempC (NAN: 25 C).
    // False (and `out` not valid) if they are too close, the readings are
    // the same, or anything isn't finite.
    static bool calibrate(float mv1, float ph1, float mv2, float ph2, float tempC, PhCalibration& out) {
        out = PhCalibration();
        if (!isfinite(mv1) || !isfinite(mv2) || !isfinite(ph1) || !isfinite(ph2)) return false;
        if (fabsf(ph2 - ph1) < 1.0f || mv1 == mv2) return false;
        const float slopeT = (mv2 - mv1) / (ph2 - ph1);
        const float t = isfinite(tempC) ? tempC : kRefC;
        out.mvPerPh25 = slopeT * (kRefC + kKelvin) / (t + kKelvin);
        out.mvAtPh7 = mv1 + slopeT * (7.0f - ph1);
        out.valid = true;
        return true;
    }

    void setCalibration(const PhCalibration& c) { cal_ = c; }
    const PhCalibration& calibration() const { return cal_; }

    // Takes the input's latest average. Returns the pH (NAN if none).
    float update(uint32_t nowMs, float tempC) {
        const AnalogSample s = input_.read();
        compensated_ = isfinite(tempC);
        lastMv_ = s.valid ? static_cast<float>(s.milliVolts) : NAN;
        ph_ = NAN;
        if (!cal_.valid || !s.valid || static_cast<uint32_t>(nowMs - s.atMs) > maxAgeMs_) return ph_;
        const float t = compensated_ ? tempC : kRefC;
        const float slope = cal_.mvPerPh25 * (t + kKelvin) / (kRefC + kKelvin);
        const float v = 7.0f + (lastMv_ - cal_.mvAtPh7) / slope;
        if (isfinite(v) && v >= -1.0f && v <= 15.0f) ph_ = v;
        return ph_;
    }

    float ph() const { return ph_; }
    float milliVolts() const { return lastMv_; }        // for calibrating: the raw reading
    bool  compensated() const { return compensated_; }  // false: 25 C was assumed

private:
    const iAnalogInput& input_;
    uint32_t      maxAgeMs_;
    PhCalibration cal_;
    float         ph_ = NAN;
    float         lastMv_ = NAN;
    bool          compensated_ = false;
};

} // namespace analog
