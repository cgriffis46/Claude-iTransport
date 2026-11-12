#pragma once
#include <math.h>
#include <stdint.h>
#include "iAnalogInput.h"

namespace analog {

// SGX Sensortech (Amphenol) MiCS-5524: a heated metal-oxide (MOS) sensor for
// reducing gases (CO, ethanol, hydrogen, ammonia, methane), e.g. on
// Adafruit's breakout (product 3199). It has no bus: the sensing layer is a
// resistor Rs that falls as reducing gas rises, read as the voltage across a
// load resistor, so it needs no transport, only an iAnalogInput (an ADC
// channel's latest average) and, optionally, a pin for the heater.
//
//   supply --- Rs ---+--- Rload --- GND          Vout = supply * Rload / (Rs + Rload)
//                    +--> Vout (--> divider) --> ADC pin
//                                                Rs = Rload * (supply - Vout) / Vout
//
//   analog::mics5524_param_t p(10000.0f);        // the board's load resistor: check yours
//   p.inputScale = 1.5f;                         // a 10k/20k divider to a 3.3 V ADC
//   p.heater = &enPin;                           // optional (analog::iGasHeater)
//   analog::Mics5524 gas(*adc.addChannel(ch), p);
//   gas.enable(nowMs);                           // heater on, warm-up starts
//   ...
//   gas.main(nowMs);                             // polled; never waits
//   if (gas.status() == analog::Mics5524Status::Ok) { float rs = gas.rsOhms(); }
//   gas.calibrateCleanAir();                     // R0 = Rs now (keep r0() in storage, setR0() at start)
//   float ratio = gas.ratio();                   // Rs/R0: 1 in clean air, lower in gas
//   float ppm = gas.ppm(analog::mics5524::coCurve());   // indicative only: see coCurve()
//
// NOT A SAFETY DEVICE. A MOS sensor can't tell its gases apart, drifts with
// humidity, temperature and age, and R0 varies 15:1 between parts. Use it to
// see that the air changed, never as a CO or gas alarm that people rely on.
//
// Never optimistically valid: heater off until enable(); Rs, the ratio and ppm
// are NAN while off, warming up, with no or a stale input, with the output at
// either rail (Open: no sensor, no supply or a cold heater; Shorted), without
// an R0 (ratio) and outside a curve's range (ppm: never extrapolated).
//
// What is from where:
//  - SGX's datasheet 1084 rev 6 (the owner's copy): the circuit above (+5 V,
//    Rs, RLOAD to ground); RLOAD at least 820 ohm or the sensing layer is
//    damaged (it may dissipate 8 mW at most; a smaller loadOhms is BadConfig);
//    R0 in air 100 k..1.5 M ohm; Rs(air)/Rs(60 ppm CO) anywhere in 1.2..50
//    ("indicative values only"); the heater on 5 V (4.9..5.1) through 82 ohm,
//    2.4 V and 32 mA typical; the Rs/R0 graph ("continuous power on, 25 C,
//    50 % RH") that mics5524::coCurve() is measured from.
//  - SGX/e2v Application Note 4 (breathalysers): wait at least 5 s after
//    power-on for a stable reading (under 10 % change of Rs in a second),
//    t90 under 2 s; Rs/Rair 0.35 at 130 ppm ethanol in breath (35 C, 95 % RH),
//    and the graph mics5524::ethanolBreathCurve() is measured from.
//  - Adafruit's guide (search excerpts): 5 V, 25..35 mA, EN high turns the
//    heater off.
//  - Not verified: the breakout's load resistor (so loadOhms has no default;
//    its schematic will say) and how long a sensor that sat unpowered needs
//    to settle. warmUpMs defaults to 60 s, a cautious choice over AN4's 5 s.
//  - Not run on a sensor.

// The heater's switch, if the board has one. On Adafruit's breakout EN high
// is OFF: the implementation drives the pin, the driver only says on or off.
class iGasHeater {
public:
    virtual ~iGasHeater() = default;
    virtual void heaterOn(bool on) = 0;
};

// ppm = a * (Rs/R0)^b between minRatio and maxRatio: a straight line on the
// maker's log-log graph for one gas: fromTwoPoints(), or the two measured
// here (mics5524::coCurve(), mics5524::ethanolBreathCurve(), below).
struct GasCurve {
    float a = 0;
    float b = 0;
    float minRatio = 0;
    float maxRatio = 0;
    bool  valid = false;

    // Two points (Rs/R0, ppm) of one gas's line; the curve is valid between
    // their ratios only. False if anything isn't finite and positive or the
    // points share a ratio or a ppm.
    static bool fromTwoPoints(float ratio1, float ppm1, float ratio2, float ppm2, GasCurve& out) {
        out = GasCurve();
        if (!(ratio1 > 0) || !(ratio2 > 0) || !(ppm1 > 0) || !(ppm2 > 0)) return false;
        if (!isfinite(ratio1) || !isfinite(ratio2) || !isfinite(ppm1) || !isfinite(ppm2)) return false;
        if (ratio1 == ratio2 || ppm1 == ppm2) return false;
        out.b = logf(ppm2 / ppm1) / logf(ratio2 / ratio1);
        out.a = ppm1 / powf(ratio1, out.b);
        out.minRatio = ratio1 < ratio2 ? ratio1 : ratio2;
        out.maxRatio = ratio1 < ratio2 ? ratio2 : ratio1;
        out.valid = isfinite(out.a) && isfinite(out.b);
        return out.valid;
    }

    float ppm(float ratio) const {
        if (!valid || !isfinite(ratio) || ratio < minRatio || ratio > maxRatio) return NAN;
        return a * powf(ratio, b);
    }
};

namespace mics5524 {

// RLOAD's minimum (datasheet 1084 rev 6).
constexpr float kMinLoadOhms = 820.0f;

// CO, from the datasheet's Rs/R0 graph (1084 rev 6, page 1; continuous power,
// 25 C, 50 % RH). The line is straight on the log-log axes: measured from the
// PDF's pixels at 1.06, 8.96, 75.4 and 635 ppm (3.30, 0.548, 0.0914, 0.0153),
// which fit Rs/R0 = 3.463 ppm^-0.8402 within 1 %. Its ends: 1 and 1000 ppm.
//
// Indicative only, by the datasheet's own figures: this line has Rs/R0 = 0.11
// at 60 ppm, and the datasheet allows a part anything from 0.83 to 0.02 there.
// The line also passes Rs/R0 = 1 at 4.4 ppm, so a sensor in clean air with R0
// from calibrateCleanAir() reads about 4 ppm, not 0. Never an alarm.
inline GasCurve coCurve() {
    GasCurve c;
    GasCurve::fromTwoPoints(3.463f, 1.0f, 0.010444f, 1000.0f, c);
    return c;
}

// Ethanol in breath, from Application Note 4's figure 1 (35 C, 95 % RH,
// 20 l/min; Rs over Rs in ethanol-free breath, not room air). Measured from
// the PDF's pixels: 0.586 at 10 ppm, 0.368 at 100, 0.350 at 130 (the note's
// table says 0.35), 0.230 at 1000; a straight line within 1 %. The slope is
// shallow: 1 % of Rs is 5 % of ppm.
inline GasCurve ethanolBreathCurve() {
    GasCurve c;
    GasCurve::fromTwoPoints(0.586f, 10.0f, 0.2296f, 1000.0f, c);
    return c;
}

} // namespace mics5524

struct mics5524_param_t {
    float    loadOhms;             // Rload: required, no default (see above); at least 820
    float    supplyMv = 5000.0f;   // across Rs + Rload
    float    inputScale = 1.0f;    // Vout = ADC pin mV * inputScale (a divider: (Rtop + Rbottom) / Rbottom).
                                   // A divider also loads Vout: give loadOhms as Rload parallel (Rtop + Rbottom).
    uint32_t warmUpMs = 60000;     // after enable(), before a reading counts (AN4: at least 5 s)
    uint32_t maxAgeMs = 2000;      // an older sample is Stale
    float    openMv = 5.0f;        // Vout at or under this: Open
    float    shortMv = 5.0f;       // Vout within this of the supply: Shorted
    iGasHeater* heater = nullptr;  // not owned; outlives the driver. nullptr: always powered

    explicit mics5524_param_t(float loadOhms_) : loadOhms(loadOhms_) {}
};

enum class Mics5524Status : uint8_t {
    Off,          // heater off (boot state)
    WarmingUp,
    Ok,
    NoInput,      // the analog input has nothing valid
    Stale,        // its sample is older than maxAgeMs
    Open,         // Vout at ground: no sensor, no supply, heater cold
    Shorted,      // Vout at the supply
    BadConfig,    // a parameter isn't finite and positive, or loadOhms is under 820
};

class Mics5524 {
public:
    Mics5524(const iAnalogInput& input, const mics5524_param_t& param)
        : input_(input), p_(param) {
        configOk_ = isfinite(p_.loadOhms) && p_.loadOhms >= mics5524::kMinLoadOhms && isfinite(p_.supplyMv) && p_.supplyMv > 0
                 && isfinite(p_.inputScale) && p_.inputScale > 0
                 && isfinite(p_.openMv) && isfinite(p_.shortMv) && p_.openMv >= 0 && p_.shortMv >= 0
                 && p_.openMv < p_.supplyMv - p_.shortMv;
    }

    // Heater on; the warm-up runs from nowMs. Enabling an enabled sensor
    // changes nothing (the warm-up isn't restarted).
    void enable(uint32_t nowMs) {
        if (enabled_) return;
        enabled_ = true;
        warm_ = false;
        onMs_ = nowMs;
        if (p_.heater) p_.heater->heaterOn(true);
        setStatus(configOk_ ? Mics5524Status::WarmingUp : Mics5524Status::BadConfig);
    }

    // Heater off, at once; readings NAN. R0 is kept.
    void disable() {
        if (p_.heater) p_.heater->heaterOn(false);
        enabled_ = false;
        warm_ = false;
        setStatus(Mics5524Status::Off);
    }

    bool enabled() const { return enabled_; }

    // Polled by the owner; reads the input's latest sample, never waits.
    Mics5524Status main(uint32_t nowMs) {
        if (!enabled_) return status_;
        if (!configOk_) { setStatus(Mics5524Status::BadConfig); return status_; }
        // Latched, so the tick's wrap (49.7 days) doesn't start a warm-up.
        if (!warm_ && static_cast<uint32_t>(nowMs - onMs_) >= p_.warmUpMs) warm_ = true;

        const AnalogSample s = input_.read();
        mv_ = s.valid ? static_cast<float>(s.milliVolts) * p_.inputScale : NAN;
        if (!s.valid) { setStatus(Mics5524Status::NoInput); return status_; }
        if (static_cast<uint32_t>(nowMs - s.atMs) > p_.maxAgeMs) { setStatus(Mics5524Status::Stale); return status_; }
        if (!warm_) { setStatus(Mics5524Status::WarmingUp); return status_; }
        if (mv_ <= p_.openMv) { setStatus(Mics5524Status::Open); return status_; }
        if (mv_ >= p_.supplyMv - p_.shortMv) { setStatus(Mics5524Status::Shorted); return status_; }

        const bool fresh = status_ != Mics5524Status::Ok || s.atMs != lastAtMs_;
        rs_ = p_.loadOhms * (p_.supplyMv - mv_) / mv_;
        status_ = Mics5524Status::Ok;
        if (fresh) { lastAtMs_ = s.atMs; new_ = true; }
        return status_;
    }

    Mics5524Status status() const { return status_; }
    uint32_t warmUpRemainingMs(uint32_t nowMs) const {
        if (!enabled_ || warm_) return 0;
        const uint32_t gone = static_cast<uint32_t>(nowMs - onMs_);
        return gone >= p_.warmUpMs ? 0 : p_.warmUpMs - gone;
    }

    // True once per new sample while Ok.
    bool newData() { const bool n = new_; new_ = false; return n; }

    float milliVolts() const { return mv_; }      // Vout (after inputScale), whenever the input is valid
    float rsOhms() const { return rs_; }          // NAN unless Ok
    float ratio() const { return (isfinite(rs_) && r0_ > 0) ? rs_ / r0_ : NAN; }
    float ppm(const GasCurve& curve) const { return curve.ppm(ratio()); }

    // The baseline: Rs in clean air, after a long warm-up. Part of the
    // sensor, not the board: keep r0() in storage and give it back.
    bool calibrateCleanAir() {
        if (status_ != Mics5524Status::Ok) return false;
        r0_ = rs_;
        return true;
    }
    bool setR0(float ohms) {
        if (!isfinite(ohms) || ohms <= 0) return false;
        r0_ = ohms;
        return true;
    }
    float r0() const { return r0_ > 0 ? r0_ : NAN; }

    // The supply as measured (it scales Rs directly).
    bool setSupplyMv(float mv) {
        if (!isfinite(mv) || mv <= p_.openMv + p_.shortMv) return false;
        p_.supplyMv = mv;
        return true;
    }

private:
    void setStatus(Mics5524Status s) {
        status_ = s;
        rs_ = NAN;
        new_ = false;
        if (s == Mics5524Status::Off || s == Mics5524Status::BadConfig) mv_ = NAN;
    }

    const iAnalogInput& input_;
    mics5524_param_t    p_;
    Mics5524Status      status_ = Mics5524Status::Off;
    bool     configOk_ = false;
    bool     enabled_ = false;
    bool     warm_ = false;
    bool     new_ = false;
    uint32_t onMs_ = 0;
    uint32_t lastAtMs_ = 0;
    float    mv_ = NAN;
    float    rs_ = NAN;
    float    r0_ = 0;
};

} // namespace analog
