#pragma once
#include <math.h>
#include <stdint.h>
#include "iAnalogInput.h"

namespace analog {

// An electrical conductivity (EC) probe behind an analog board (DFRobot's
// Gravity EC or TDS boards and the like) read through an iAnalogInput.
// Board-independent: the board's output is taken as linear in the
// conductivity, through a zero point (its output with the probe dry), and
// a one-point calibration in a standard solution (1.413 mS/cm or 12.88
// mS/cm) gives the gain.
//
//   analog::EcProbe ec(*adc.addChannel(ADC_CHANNEL_5));
//   analog::EcCalibration cal;
//   analog::EcProbe::calibrate(1180.0f, 1.413f, 21.0f, 0.0f, cal);   // mV in 1.413 mS/cm at 21 C
//   ec.setCalibration(cal);
//   ec.update(nowMs, waterC);
//   float ms = ec.ecMsPerCm();       // at 25 C; NAN: no calibration, stale or bad input
//   float ppm = ec.tdsPpm();         // ecMsPerCm * 1000 * tdsFactor
//
// Temperature: reported at 25 C with the usual linear correction, EC25 =
// EC / (1 + alpha (T - 25)), alpha 0.02 per degree by default (general
// knowledge; nutrient solutions are about 0.019..0.021). A temperature that
// is NAN uses 25 C, and compensated() says so: the reading is then the
// conductivity at the water's own temperature.
//
// TDS is only EC scaled: 0.5 (the "500" scale, NaCl) by default; 0.7 (the
// "700" scale, KCl, common for hydroponics in the US). General knowledge.
//
// Never optimistically valid: NAN until calibrated, when the input isn't
// valid or is older than maxAgeMs, and when the output is more than
// kBelowZeroMv under the zero point (a disconnected board). A reading just
// under zero is 0.
struct EcCalibration {
    float zeroMv = 0;           // the board's output with the probe in air
    float msPerCmPerMv = 0;     // gain, at 25 C
    float alphaPerC = 0.02f;    // temperature coefficient
    bool  valid = false;
};

class EcProbe {
public:
    static constexpr float kRefC = 25.0f;
    static constexpr float kBelowZeroMv = 50.0f;

    explicit EcProbe(const iAnalogInput& input, uint32_t maxAgeMs = 2000, float tdsFactor = 0.5f)
        : input_(input), maxAgeMs_(maxAgeMs), tdsFactor_(tdsFactor) {}

    // One standard: its EC at 25 C (on its label), the board's output in it
    // at tempC (NAN: 25 C), and the output dry. False if the standard
    // doesn't read above the zero point, or anything isn't finite.
    static bool calibrate(float mv, float standardMsPerCm25, float tempC, float zeroMv,
                          EcCalibration& out, float alphaPerC = 0.02f) {
        out = EcCalibration();
        if (!isfinite(mv) || !isfinite(standardMsPerCm25) || !isfinite(zeroMv) || !isfinite(alphaPerC)) return false;
        if (standardMsPerCm25 <= 0 || mv - zeroMv < 1.0f) return false;
        const float t = isfinite(tempC) ? tempC : kRefC;
        // The standard's EC at its temperature, over the board's span.
        const float ecAtT = standardMsPerCm25 * (1.0f + alphaPerC * (t - kRefC));
        out.zeroMv = zeroMv;
        out.msPerCmPerMv = ecAtT / (mv - zeroMv);
        out.alphaPerC = alphaPerC;
        out.valid = true;
        return true;
    }

    void setCalibration(const EcCalibration& c) { cal_ = c; }
    const EcCalibration& calibration() const { return cal_; }

    float update(uint32_t nowMs, float tempC) {
        const AnalogSample s = input_.read();
        compensated_ = isfinite(tempC);
        lastMv_ = s.valid ? static_cast<float>(s.milliVolts) : NAN;
        ec_ = NAN;
        if (!cal_.valid || !s.valid || static_cast<uint32_t>(nowMs - s.atMs) > maxAgeMs_) return ec_;
        const float span = lastMv_ - cal_.zeroMv;
        if (span < -kBelowZeroMv) return ec_;
        const float t = compensated_ ? tempC : kRefC;
        const float ecAtT = (span > 0 ? span : 0.0f) * cal_.msPerCmPerMv;
        const float div = 1.0f + cal_.alphaPerC * (t - kRefC);
        if (div > 0.1f) ec_ = ecAtT / div;
        return ec_;
    }

    float ecMsPerCm() const { return ec_; }
    float tdsPpm() const { return isfinite(ec_) ? ec_ * 1000.0f * tdsFactor_ : NAN; }
    float milliVolts() const { return lastMv_; }
    bool  compensated() const { return compensated_; }

private:
    const iAnalogInput& input_;
    uint32_t      maxAgeMs_;
    float         tdsFactor_;
    EcCalibration cal_;
    float         ec_ = NAN;
    float         lastMv_ = NAN;
    bool          compensated_ = false;
};

} // namespace analog
