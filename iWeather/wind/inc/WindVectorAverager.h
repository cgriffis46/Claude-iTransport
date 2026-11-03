#pragma once
// Wind statistics over a sliding window of the last N sample slots.
//
// Each slot is one sampling instant: a (direction, speed) pair, or
// "missing". Missing slots keep the window true to time (N slots are
// always N periods) and are left out of every average.
//
// Sums are exact integers (speed in cm/s, unit vectors in Q15), so the
// running sums never drift and add() is O(1) without re-summing.
// RAM: 12 bytes a slot (600 slots, 10 minutes at 1 Hz: 7.2 KB).
//
// Statistics (directions meteorological, "from", clockwise from north):
//   vectorMeanDirectionDeg      speed weighted: the mean wind vector's direction
//   resultantSpeed              that vector's length (m/s)
//   unitVectorMeanDirectionDeg  mean of unit vectors (speed ignored)
//   scalarMeanSpeed             plain mean speed (m/s)
//   steadiness                  resultant / scalar mean, 1 = perfectly steady
//   sigmaThetaDeg               Yamartino's (1984) estimate of the direction's
//                               standard deviation (formula from general
//                               knowledge, not the paper)
//   u, v                        mean wind components, u toward east, v toward north
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include "WindTypes.h"

namespace wind {

template <size_t N>
class WindVectorAverager {
    static_assert(N >= 1 && N <= 32768, "int32 sums hold at most 32768 slots of Q15 or cm/s");

public:
    struct Statistics {
        float vectorMeanDirectionDeg = 0;
        float resultantSpeed = 0;
        float unitVectorMeanDirectionDeg = 0;
        float scalarMeanSpeed = 0;
        float steadiness = 0;
        float sigmaThetaDeg = 0;
        float u = 0, v = 0;
        uint16_t validSamples = 0;
        uint16_t slotsFilled = 0;
    };

    static constexpr size_t capacity() { return N; }

    void add(float directionDeg, float speedMps) {
        if (!(speedMps >= 0.0f)) speedMps = 0.0f;  // also catches NaN
        if (speedMps > kMaxSpeed) speedMps = kMaxSpeed;
        const float r = angle::wrap360(directionDeg) * angle::kDegToRad;
        const float s = sinf(r), c = cosf(r);
        Slot n;
        n.x = static_cast<int16_t>(lroundf(speedMps * s * 100.0f));
        n.y = static_cast<int16_t>(lroundf(speedMps * c * 100.0f));
        n.s = static_cast<uint16_t>(lroundf(speedMps * 100.0f));
        n.sinQ = static_cast<int16_t>(lroundf(s * 32767.0f));
        n.cosQ = static_cast<int16_t>(lroundf(c * 32767.0f));
        n.valid = 1;
        push(n);
    }

    void addMissing() { push(Slot{}); }

    void clear() {  // the ring's contents are ignored once filled_ is 0
        sumX_ = sumY_ = sumS_ = sumSin_ = sumCos_ = 0;
        head_ = filled_ = valid_ = 0;
    }

    size_t validCount() const { return valid_; }
    size_t slotsFilled() const { return filled_; }

    // False (out untouched) if the window holds no valid sample.
    bool compute(Statistics& out) const {
        if (valid_ == 0) return false;
        const float n = static_cast<float>(valid_);
        const float mx = static_cast<float>(sumX_) / (100.0f * n);  // mean of s * sin
        const float my = static_cast<float>(sumY_) / (100.0f * n);  // mean of s * cos
        const float ms = static_cast<float>(sumS_) / (100.0f * n);
        const float sa = static_cast<float>(sumSin_) / (32767.0f * n);
        const float ca = static_cast<float>(sumCos_) / (32767.0f * n);

        out.resultantSpeed = sqrtf(mx * mx + my * my);
        out.vectorMeanDirectionDeg = angle::wrap360(atan2f(mx, my) * angle::kRadToDeg);
        out.unitVectorMeanDirectionDeg = angle::wrap360(atan2f(sa, ca) * angle::kRadToDeg);
        out.scalarMeanSpeed = ms;
        out.steadiness = ms > 0.0f ? out.resultantSpeed / ms : 0.0f;
        out.u = -mx;  // the "from" vector turned into the flow
        out.v = -my;

        float r2 = sa * sa + ca * ca;
        if (r2 > 1.0f) r2 = 1.0f;
        const float eps = sqrtf(1.0f - r2);
        const float sigma = asinf(eps) * (1.0f + 0.1547005f * eps * eps * eps);  // 2/sqrt(3) - 1
        out.sigmaThetaDeg = sigma * angle::kRadToDeg;

        out.validSamples = static_cast<uint16_t>(valid_);
        out.slotsFilled = static_cast<uint16_t>(filled_);
        return true;
    }

private:
    static constexpr float kMaxSpeed = 300.0f;  // keeps x and y in int16 cm/s

    struct Slot {
        int16_t x = 0, y = 0;        // speed * sin / cos, cm/s
        uint16_t s = 0;              // speed, cm/s
        int16_t sinQ = 0, cosQ = 0;  // unit vector, Q15
        uint8_t valid = 0;
    };

    void push(const Slot& n) {
        if (filled_ == N) {  // the oldest slot goes
            const Slot& o = ring_[head_];
            if (o.valid) {
                sumX_ -= o.x; sumY_ -= o.y; sumS_ -= o.s; sumSin_ -= o.sinQ; sumCos_ -= o.cosQ;
                --valid_;
            }
        } else {
            ++filled_;
        }
        ring_[head_] = n;
        if (n.valid) {
            sumX_ += n.x; sumY_ += n.y; sumS_ += n.s; sumSin_ += n.sinQ; sumCos_ += n.cosQ;
            ++valid_;
        }
        head_ = (head_ + 1) % N;
    }

    Slot ring_[N];
    int32_t sumX_ = 0, sumY_ = 0, sumS_ = 0, sumSin_ = 0, sumCos_ = 0;
    size_t head_ = 0, filled_ = 0, valid_ = 0;
};

}  // namespace wind
