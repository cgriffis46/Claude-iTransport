#pragma once
// A decorator: an iWindVane whose direction is the speed-weighted vector
// mean over a sliding window, made from any iWindVane and any iAnemometer.
// Callers can't tell it from a raw vane.
//
//   wind::VectorMeanWindVane<120> twoMinute(vane, anemometer);  // 120 x 1 s
//   wind::VectorMeanWindVane<600> tenMinute(vane, anemometer);  // 600 x 1 s
//
// Every samplePeriodMs (start to start) the latest direction and speed are
// paired; both must be Ok and no older than maxSampleAgeMs, or the slot is
// missing. Poll the vane at least as fast as the anemometer's gate time and
// set samplePeriodMs to that gate time for the best pairing.
//
// The wrapped vane and anemometer are NOT polled here: the owner polls
// each object once a loop (they may be shared by several means). Both must
// outlive this object.
#include "WindVectorAverager.h"
#include "iWind.h"

namespace wind {

template <size_t N>
class VectorMeanWindVane final : public iWindVane {
public:
    using Statistics = typename WindVectorAverager<N>::Statistics;

    struct Config {
        uint32_t samplePeriodMs = 1000;  // the window is N * samplePeriodMs
        uint32_t maxSampleAgeMs = 1500;
        float calmThresholdMps = 0.5f;   // scalar mean under this: Calm
        float minValidFraction = 0.75f;  // of N slots, before the result is Ok
    };

    VectorMeanWindVane(const iWindVane& vane, const iAnemometer& anemometer)
        : VectorMeanWindVane(vane, anemometer, Config{}) {}
    VectorMeanWindVane(const iWindVane& vane, const iAnemometer& anemometer, const Config& cfg)
        : vane_(vane), anemometer_(anemometer), cfg_(cfg) {}

    void main(uint32_t nowMs) override {
        if (!started_) {
            started_ = true;
            nextMs_ = nowMs;
        }
        if (static_cast<int32_t>(nowMs - nextMs_) < 0) return;
        nextMs_ += cfg_.samplePeriodMs;  // start to start
        if (static_cast<int32_t>(nowMs - nextMs_) >= 0) nextMs_ = nowMs + cfg_.samplePeriodMs;  // fell behind

        const Reading d = vane_.direction();
        const Reading s = anemometer_.speed();
        if (d.fresh(nowMs, cfg_.maxSampleAgeMs) && s.fresh(nowMs, cfg_.maxSampleAgeMs))
            avg_.add(d.value, s.value);
        else
            avg_.addMissing();
        update(nowMs);
    }

    Reading direction() const override { return reading_; }

    // The window's full statistics; false if it holds no valid sample.
    bool statistics(Statistics& out) const { return avg_.compute(out); }

    void reset() {
        avg_.clear();
        reading_ = Reading{};
    }

private:
    void update(uint32_t nowMs) {
        Statistics st;
        reading_.atMs = nowMs;
        const size_t needed = static_cast<size_t>(cfg_.minValidFraction * static_cast<float>(N) + 0.5f);
        if (!avg_.compute(st) || avg_.validCount() < (needed ? needed : 1)) {
            reading_.status = Status::InsufficientData;
        } else if (st.scalarMeanSpeed < cfg_.calmThresholdMps) {
            reading_.status = Status::Calm;  // reported as "calm" (0) by convention
        } else {
            reading_.value = st.vectorMeanDirectionDeg;
            reading_.status = Status::Ok;
        }
    }

    const iWindVane& vane_;
    const iAnemometer& anemometer_;
    Config cfg_;
    WindVectorAverager<N> avg_;
    Reading reading_{};
    uint32_t nextMs_ = 0;
    bool started_ = false;
};

}  // namespace wind
