// Host test for iWeather/wind: the vector averager, the vector-mean
// decorator, the RS485 vane on the real ModbusRtuMaster over a simulated
// vane board, and the analog vane. No hardware, HAL or RTOS:
//
//   g++ -std=c++17 -Wall -Wextra -I../inc -I../../../iTransport/itransport/inc
//       wind_test.cpp ../../../iTransport/itransport/src/ModbusRtuMaster.cpp -o wind_test
#include <cmath>
#include <cstdio>
#include <deque>
#include <vector>

#include "AdcWindVane.h"
#include "ModbusRtuMaster.h"
#include "Rs485WindVane.h"
#include "VectorMeanWindVane.h"
#include "WindVectorAverager.h"

using namespace wind;

static int g_pass = 0, g_fail = 0;
static void check(bool ok, const char* what, int line) {
    if (ok) { ++g_pass; return; }
    ++g_fail;
    std::printf("  FAIL line %d: %s\n", line, what);
}
#define CHECK(c) check((c), #c, __LINE__)
#define NEAR(a, b, tol) check(std::fabs((a) - (b)) <= (tol), #a " ~ " #b, __LINE__)
#define ANGLE_NEAR(a, b, tol) check(std::fabs(angle::diff((a), (b))) <= (tol), #a " ~ " #b " (angle)", __LINE__)

// ---- the vane board: a Modbus RTU slave behind an iTransport ------------
// Answers arrive a few ms after the request, as from a real slave.
class SimVaneBoard : public iTransport {
public:
    uint8_t address = wvreg::kDefaultAddress;
    uint16_t in[wvreg::kInputCount] = {wvreg::MagnetDetected, 0, 80, 2000, 0, 0x0101};
    bool silent = false, corruptCrc = false, autoCount = true;
    uint32_t now = 0;

    bool write(const uint8_t* d, size_t n) override {
        if (silent || n != 8 || d[0] != address || modbus::crc16(d, 6) != (d[6] | d[7] << 8)) return true;
        if (d[1] != 0x04) return reply({address, uint8_t(d[1] | 0x80), 0x01});
        const uint16_t start = uint16_t(d[2] << 8 | d[3]), count = uint16_t(d[4] << 8 | d[5]);
        if (start + count > wvreg::kInputCount) return reply({address, 0x84, 0x02});
        if (autoCount) ++in[wvreg::SampleCounter];
        std::vector<uint8_t> f{address, 0x04, uint8_t(2 * count)};
        for (int i = 0; i < count; ++i) {
            f.push_back(uint8_t(in[start + i] >> 8));
            f.push_back(uint8_t(in[start + i] & 0xFF));
        }
        return reply(f);
    }
    void setRxSink(iTransportRxSink& s) override { sink = &s; }
    void advance(uint32_t t) {
        now = t;
        while (!rx.empty() && rx.front().first <= now) {
            if (sink) sink->onByteReceived(rx.front().second);
            rx.pop_front();
        }
    }

private:
    bool reply(std::vector<uint8_t> f) {
        uint16_t crc = modbus::crc16(f.data(), f.size());
        if (corruptCrc) crc ^= 0x5555;
        f.push_back(uint8_t(crc & 0xFF));
        f.push_back(uint8_t(crc >> 8));
        uint32_t at = now + 3;                    // turnaround
        for (size_t i = 0; i < f.size(); ++i) rx.emplace_back(at + uint32_t(i / 2), f[i]);  // ~19200 baud
        return true;
    }
    iTransportRxSink* sink = nullptr;
    std::deque<std::pair<uint32_t, uint8_t>> rx;
};

class FakeAnemometer : public iAnemometer {
public:
    float mps = 0;
    bool ok = true;
    void main(uint32_t now) override {
        r_.value = mps; r_.atMs = now; r_.status = ok ? Status::Ok : Status::Timeout;
    }
    Reading speed() const override { return r_; }
private:
    Reading r_{};
};

class FakeVane : public WindVaneBase {  // a vane set directly
public:
    float deg = 0;
    void main(uint32_t now) override { publish(deg, now); }
};

class FakeAdc : public iAnalogInput {
public:
    AnalogSample s;
    AnalogSample read() const override { return s; }
};

// ---- tests ------------------------------------------------------------------
static void testAveragerBasics() {
    WindVectorAverager<60> a;
    WindVectorAverager<60>::Statistics st;
    CHECK(!a.compute(st));
    for (int i = 0; i < 60; ++i) a.add(90, 5);
    CHECK(a.compute(st));
    NEAR(st.vectorMeanDirectionDeg, 90, 0.05f);
    NEAR(st.resultantSpeed, 5, 0.01f);
    NEAR(st.scalarMeanSpeed, 5, 0.01f);
    NEAR(st.steadiness, 1, 0.001f);
    NEAR(st.sigmaThetaDeg, 0, 0.6f);  // Q15 rounding leaves a fraction of a degree
    NEAR(st.u, -5, 0.01f);            // wind FROM the east blows toward the west
    NEAR(st.v, 0, 0.01f);
}

static void testNorthWrap() {
    WindVectorAverager<100> a;
    WindVectorAverager<100>::Statistics st;
    for (int i = 0; i < 100; ++i) a.add(i % 2 ? 350 : 10, 4);  // an arithmetic mean says 180
    a.compute(st);
    ANGLE_NEAR(st.vectorMeanDirectionDeg, 0, 0.1f);
    ANGLE_NEAR(st.unitVectorMeanDirectionDeg, 0, 0.1f);
    NEAR(st.sigmaThetaDeg, 10, 0.5f);
}

static void testSpeedWeighting() {
    // Half the time strong from the north, half light from the east.
    WindVectorAverager<100> a;
    WindVectorAverager<100>::Statistics st;
    for (int i = 0; i < 100; ++i) i % 2 ? a.add(0, 10) : a.add(90, 2);
    a.compute(st);
    const float expect = std::atan2(1.0f, 5.0f) * angle::kRadToDeg;  // mean (x, y) = (1, 5)
    NEAR(st.vectorMeanDirectionDeg, expect, 0.05f);                  // 11.3 deg
    NEAR(st.unitVectorMeanDirectionDeg, 45, 0.05f);                  // speed ignored
    NEAR(st.resultantSpeed, std::sqrt(26.0f), 0.01f);
    NEAR(st.scalarMeanSpeed, 6, 0.01f);
}

static void testSlidingAndMissing() {
    WindVectorAverager<10> a;
    WindVectorAverager<10>::Statistics st;
    for (int i = 0; i < 10; ++i) a.add(0, 3);
    for (int i = 0; i < 10; ++i) a.add(180, 3);  // the window wholly replaced
    a.compute(st);
    ANGLE_NEAR(st.vectorMeanDirectionDeg, 180, 0.05f);
    for (int i = 0; i < 4; ++i) a.addMissing();
    CHECK(a.validCount() == 6 && a.slotsFilled() == 10);
    for (int i = 0; i < 6; ++i) a.addMissing();
    CHECK(!a.compute(st));
    // A long run: the integer sums must not drift.
    for (int i = 0; i < 100000; ++i) a.add(float(i % 360), 0.37f + float(i % 7));
    for (int i = 0; i < 10; ++i) a.add(270, 2);
    a.compute(st);
    ANGLE_NEAR(st.vectorMeanDirectionDeg, 270, 0.05f);
    NEAR(st.resultantSpeed, 2, 0.001f);
    a.add(0, NAN);  // NaN speed counts as calm, not as poison
    a.add(0, 1e6f); // clamped
    CHECK(a.compute(st) && std::isfinite(st.resultantSpeed) && st.scalarMeanSpeed <= 300.0f);
}

static void testDecorator() {
    FakeVane vane;
    FakeAnemometer anem;
    VectorMeanWindVane<10>::Config cfg;
    cfg.samplePeriodMs = 100; cfg.maxSampleAgeMs = 150; cfg.minValidFraction = 0.8f;
    VectorMeanWindVane<10> mean(vane, anem, cfg);
    iWindVane& asVane = mean;  // looks like any vane

    uint32_t t = 0;
    auto run = [&](uint32_t ms) {
        for (uint32_t end = t + ms; t < end; t += 10) { vane.main(t); anem.main(t); mean.main(t); }
    };

    CHECK(asVane.direction().status == Status::NotReady && std::isnan(asVane.directionDeg()));
    vane.deg = 350; anem.mps = 6;
    run(500);  // 5 samples, 8 needed
    CHECK(asVane.direction().status == Status::InsufficientData);
    run(500);
    CHECK(asVane.direction().status == Status::Ok);
    ANGLE_NEAR(asVane.directionDeg(), 350, 0.1f);

    anem.mps = 0.2f;
    run(1000);
    CHECK(asVane.direction().status == Status::Calm && std::isnan(asVane.directionDeg()));

    anem.mps = 6; anem.ok = false;  // the anemometer dies: slots go missing
    run(1000);
    CHECK(asVane.direction().status == Status::InsufficientData);

    VectorMeanWindVane<10>::Statistics st;
    anem.ok = true; vane.deg = 20;
    run(1000);
    CHECK(mean.statistics(st) && st.validSamples == 10);
    ANGLE_NEAR(st.vectorMeanDirectionDeg, 20, 0.1f);

    // Late polls don't stretch the window: 10 samples a second at 100 ms
    // even when main() runs every 30 ms.
    mean.reset();
    for (uint32_t end = t + 1000; t < end; t += 30) { vane.main(t); anem.main(t); mean.main(t); }
    CHECK(mean.statistics(st) && st.slotsFilled == 10);
}

static void testRs485() {
    SimVaneBoard board;
    modbus::ModbusRtuMaster bus(board);
    Rs485WindVane vane(bus);
    uint32_t t = 0;
    auto run = [&](uint32_t ms) {
        for (uint32_t end = t + ms; t != end; ++t) { board.advance(t); bus.main(t); vane.main(t); }
    };

    CHECK(vane.direction().status == Status::NotReady);
    board.in[wvreg::RawAngle] = 1024;  // 90 deg
    run(300);
    CHECK(vane.direction().status == Status::Ok);
    ANGLE_NEAR(vane.directionDeg(), 90, 0.01f);
    CHECK(vane.diagnostics().agc == 80 && vane.diagnostics().firmware == 0x0101);

    const uint32_t polls0 = vane.diagnostics().polls;
    run(1000);
    CHECK(vane.diagnostics().polls - polls0 == 4);  // 250 ms start to start

    WindVaneBase::Calibration cal;
    cal.reversed = true; cal.northOffsetDeg = 10;
    vane.setCalibration(cal);
    run(300);
    ANGLE_NEAR(vane.directionDeg(), 280, 0.01f);  // -90 + 10
    vane.setCalibration({});

    board.in[wvreg::Status] = 0;  // the magnet fell off
    run(300);
    CHECK(vane.direction().status == Status::SensorFault);
    board.in[wvreg::Status] = wvreg::MagnetDetected | wvreg::SensorI2cFault;
    run(300);
    CHECK(vane.direction().status == Status::SensorFault);
    board.in[wvreg::Status] = wvreg::MagnetDetected | wvreg::MagnetTooWeak;  // a warning only
    run(300);
    CHECK(vane.direction().status == Status::Ok);

    board.corruptCrc = true;
    run(500);  // two failures: the reading just ages
    CHECK(vane.direction().status == Status::Ok);
    run(500);
    CHECK(vane.direction().status == Status::CommError);
    CHECK(bus.counters().crcErrors >= 3);
    board.corruptCrc = false;
    run(300);
    CHECK(vane.direction().status == Status::Ok);

    board.silent = true;
    run(1500);
    CHECK(vane.direction().status == Status::Timeout);
    CHECK(vane.direction().value > 89.9f);  // the last good value kept
    board.silent = false;

    board.autoCount = false;  // the board's firmware hung: answers, data frozen
    run(3000);
    CHECK(vane.direction().status == Status::Stale);
    board.autoCount = true;
    run(300);
    CHECK(vane.direction().status == Status::Ok);

    // A second device on the same bus that isn't there: the vane keeps going.
    Rs485WindVane::Config c2; c2.slaveAddress = 9;
    Rs485WindVane ghost(bus, c2);
    for (uint32_t end = t + 2000; t != end; ++t) { board.advance(t); bus.main(t); vane.main(t); ghost.main(t); }
    CHECK(vane.direction().status == Status::Ok);
    CHECK(ghost.direction().status == Status::Timeout);

    // Across the tick wrap.
    SimVaneBoard b2;
    modbus::ModbusRtuMaster bus2(b2);
    Rs485WindVane v2(bus2);
    b2.in[wvreg::RawAngle] = 2048;
    for (t = 0xFFFFFF00u; t != 0x200u; ++t) { b2.advance(t); bus2.main(t); v2.main(t); }
    CHECK(v2.direction().status == Status::Ok && v2.diagnostics().polls >= 2);
    ANGLE_NEAR(v2.directionDeg(), 180, 0.01f);
}

static void testRs485WithMean() {
    SimVaneBoard board;
    modbus::ModbusRtuMaster bus(board);
    Rs485WindVane vane(bus);
    FakeAnemometer anem;
    VectorMeanWindVane<120> twoMin(vane, anem);
    board.in[wvreg::RawAngle] = 3072;  // 270 deg
    anem.mps = 4;
    uint32_t t = 0;
    for (; t < 130000; ++t) { board.advance(t); bus.main(t); vane.main(t); anem.main(t); twoMin.main(t); }
    VectorMeanWindVane<120>::Statistics st;
    CHECK(twoMin.direction().status == Status::Ok && twoMin.statistics(st) && st.validSamples == 120);
    ANGLE_NEAR(twoMin.directionDeg(), 270, 0.1f);
}

static void testAdc() {
    FakeAdc adc;
    AdcWindVane::Config cfg;
    cfg.mvAt0 = 500; cfg.mvAt360 = 4500;  // AS5600 10-90 % at 5 V
    AdcWindVane vane(adc, cfg);

    vane.main(0);
    CHECK(vane.direction().status == Status::NotReady);
    adc.s.valid = true; adc.s.milliVolts = 2500; adc.s.atMs = 900;
    vane.main(1000);
    CHECK(vane.direction().status == Status::Ok);
    NEAR(vane.directionDeg(), 180, 0.01f);
    vane.main(1100);  // within periodMs: not read
    adc.s.milliVolts = 20; adc.s.atMs = 1200;  // a broken wire
    vane.main(1250);
    CHECK(vane.direction().status == Status::OutOfRange);
    NEAR(vane.direction().value, 180, 0.01f);  // last good value kept
    adc.s.milliVolts = 4540;  // within the tolerance
    vane.main(1500);
    CHECK(vane.direction().status == Status::Ok);
    vane.main(3000);  // sampler stopped publishing
    CHECK(vane.direction().status == Status::Stale);
    adc.s.valid = false;  // ADC fault
    vane.main(3250);
    CHECK(vane.direction().status == Status::Stale);
}

int main() {
    testAveragerBasics();
    testNorthWrap();
    testSpeedWeighting();
    testSlidingAndMissing();
    testDecorator();
    testRs485();
    testRs485WithMean();
    testAdc();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
