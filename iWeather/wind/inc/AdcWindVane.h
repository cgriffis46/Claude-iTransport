#pragma once
// iWindVane for a vane with a linear analog output (an AS5600's OUT pin,
// a potentiometer vane, a 0-5 V industrial vane) on an iAnalogInput
// (itransport: EspIdfAdcScanner, or an STM32 ADC behind one). Kept for
// analog vanes; Claude-WX's own vane uses the RS485 board.
//
// Prefer an output band that doesn't start at 0 V (AS5600 OUTS 10-90 %,
// 0.5-4.5 V at 5 V): an open or shorted wire then reads OutOfRange rather
// than a perfectly good "north". Values are at the ADC pin: scale the band
// for any divider in front of it.
#include "WindVaneBase.h"
#include "iAnalogInput.h"

namespace wind {

class AdcWindVane final : public WindVaneBase {
public:
    struct Config {
        int32_t mvAt0 = 0;          // output at 0 deg
        int32_t mvAt360 = 3300;     // output just before it wraps back to mvAt0
        int32_t toleranceMv = 50;   // allowed past the band before OutOfRange
        uint32_t periodMs = 250;    // how often the input is read
        uint32_t maxAgeMs = 1000;   // an older sample is Stale
    };

    // in must outlive the vane.
    explicit AdcWindVane(const iAnalogInput& in) : AdcWindVane(in, Config{}) {}
    AdcWindVane(const iAnalogInput& in, const Config& cfg) : in_(in), cfg_(cfg) {}

    void main(uint32_t nowMs) override {
        if (started_ && static_cast<uint32_t>(nowMs - lastMs_) < cfg_.periodMs) return;
        started_ = true;
        lastMs_ = nowMs;

        const AnalogSample s = in_.read();
        if (!s.valid) {
            if (direction().status != Status::NotReady) publishFault(Status::Stale, nowMs);
            return;  // the ADC isn't running yet: NotReady
        }
        if (static_cast<uint32_t>(nowMs - s.atMs) > cfg_.maxAgeMs) {
            publishFault(Status::Stale, nowMs);
            return;
        }
        if (s.milliVolts < cfg_.mvAt0 - cfg_.toleranceMv || s.milliVolts > cfg_.mvAt360 + cfg_.toleranceMv) {
            publishFault(Status::OutOfRange, nowMs);
            return;
        }
        const float span = static_cast<float>(cfg_.mvAt360 - cfg_.mvAt0);
        publish(static_cast<float>(s.milliVolts - cfg_.mvAt0) * 360.0f / span, nowMs);
    }

private:
    const iAnalogInput& in_;
    Config cfg_;
    uint32_t lastMs_ = 0;
    bool started_ = false;
};

}  // namespace wind
