// Host test for analog::Mics5524 over a fake iAnalogInput and heater pin:
// off at boot, the heater switched on real changes only, the warm-up (and
// the tick's wrap during and after it), Rs from the divider (with an input
// divider and a measured supply), R0 and the ratio, a two-point gas curve
// that never extrapolates, the CO and breath ethanol lines measured from
// SGX's graphs, and NAN for every state that isn't Ok (no input,
// stale, open, shorted, bad parameters, disabled).
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Ianalog/inc -I../iTransport/itransport/inc analog/test/mics5524_test.cpp -o mics5524_test
#include <math.h>
#include <stdio.h>
#include "Mics5524.h"

using namespace analog;
using St = Mics5524Status;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
static bool near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

struct FakeInput : iAnalogInput {
    AnalogSample s;
    AnalogSample read() const override { return s; }
    void set(int32_t mv, uint32_t at) { s.milliVolts = mv; s.atMs = at; s.samples = 40; s.valid = true; }
};

struct FakeHeater : iGasHeater {
    bool on = false;
    int  calls = 0;
    void heaterOn(bool o) override { on = o; ++calls; }
};

static void testLifeCycle() {
    FakeInput in;
    FakeHeater h;
    mics5524_param_t p(10000.0f);
    p.heater = &h;
    p.warmUpMs = 60000;
    Mics5524 gas(in, p);

    // Boot: off, the heater untouched, nothing reported even with a good input.
    in.set(500, 0);
    CHECK(gas.status() == St::Off && !gas.enabled() && h.calls == 0);
    CHECK(gas.main(0) == St::Off && isnan(gas.rsOhms()) && isnan(gas.milliVolts()) && !gas.newData());
    CHECK(!gas.calibrateCleanAir());

    gas.enable(1000);
    CHECK(h.on && h.calls == 1 && gas.status() == St::WarmingUp && gas.warmUpRemainingMs(1000) == 60000);
    gas.enable(5000);                                        // again: nothing restarts
    CHECK(h.calls == 1 && gas.warmUpRemainingMs(5000) == 56000);

    in.set(500, 30000);
    CHECK(gas.main(30000) == St::WarmingUp && isnan(gas.rsOhms()) && !gas.newData());
    CHECK(near(gas.milliVolts(), 500, 0.01f));               // the raw voltage is there
    CHECK(!gas.calibrateCleanAir() && isnan(gas.r0()));
    in.set(500, 60999);
    CHECK(gas.main(60999) == St::WarmingUp && gas.warmUpRemainingMs(60999) == 1);

    // Warm: Rs = 10k * (5000 - 500) / 500.
    in.set(500, 61000);
    CHECK(gas.main(61000) == St::Ok && near(gas.rsOhms(), 90000.0f, 1.0f));
    CHECK(gas.warmUpRemainingMs(61000) == 0);
    CHECK(gas.newData() && !gas.newData());
    CHECK(gas.main(61010) == St::Ok && !gas.newData());      // the same sample: not new
    in.set(1000, 61100);
    CHECK(gas.main(61100) == St::Ok && gas.newData() && near(gas.rsOhms(), 40000.0f, 1.0f));

    // Off at once; R0 kept; on again warms up again.
    CHECK(gas.calibrateCleanAir() && near(gas.r0(), 40000.0f, 1.0f));
    gas.disable();
    CHECK(!h.on && h.calls == 2 && gas.status() == St::Off);
    CHECK(isnan(gas.rsOhms()) && isnan(gas.ratio()) && isnan(gas.milliVolts()) && !gas.newData());
    CHECK(near(gas.r0(), 40000.0f, 1.0f));
    in.set(1000, 70000);
    CHECK(gas.main(70000) == St::Off);
    gas.enable(70000);
    CHECK(h.on && h.calls == 3 && gas.main(70000) == St::WarmingUp);
    in.set(1000, 130000);
    CHECK(gas.main(130000) == St::Ok && near(gas.ratio(), 1.0f, 1e-4f));
}

static void testFaults() {
    FakeInput in;
    mics5524_param_t p(10000.0f);
    p.warmUpMs = 3000;
    Mics5524 gas(in, p);                                     // no heater pin: always powered
    gas.enable(0);

    // Input faults show during the warm-up too.
    CHECK(gas.main(10) == St::NoInput && isnan(gas.milliVolts()));
    in.set(500, 10);
    CHECK(gas.main(2010) == St::WarmingUp);                  // 2 s old: still fresh
    CHECK(gas.main(2011) == St::Stale);
    // A cold sensor at the rail isn't a fault yet.
    in.set(0, 2500);
    CHECK(gas.main(2500) == St::WarmingUp);

    in.set(500, 3000);
    CHECK(gas.main(3000) == St::Ok && gas.newData());
    CHECK(gas.setR0(90000.0f) && near(gas.ratio(), 1.0f, 1e-4f));

    in.set(5, 3100);                                         // at ground
    CHECK(gas.main(3100) == St::Open && isnan(gas.rsOhms()) && isnan(gas.ratio()) && !gas.newData());
    CHECK(near(gas.milliVolts(), 5, 0.01f));
    in.set(6, 3200);
    CHECK(gas.main(3200) == St::Ok && near(gas.rsOhms(), 10000.0f * 4994 / 6, 10.0f));
    in.set(4995, 3300);                                      // at the supply
    CHECK(gas.main(3300) == St::Shorted && isnan(gas.rsOhms()));
    in.set(4994, 3400);
    CHECK(gas.main(3400) == St::Ok && near(gas.rsOhms(), 10000.0f * 6 / 4994, 0.01f));
    in.set(6000, 3500);                                      // above the supply
    CHECK(gas.main(3500) == St::Shorted);

    in.set(500, 3600);
    CHECK(gas.main(3600) == St::Ok && gas.newData());
    CHECK(gas.main(5601) == St::Stale && isnan(gas.rsOhms()) && !gas.calibrateCleanAir());
    // Back with the very same sample time after a fault: new again.
    CHECK(gas.main(5600) == St::Ok && gas.newData());
    in.s.valid = false;
    CHECK(gas.main(5600) == St::NoInput && isnan(gas.rsOhms()));

    CHECK(!gas.setR0(0) && !gas.setR0(-1) && !gas.setR0(NAN) && near(gas.r0(), 90000.0f, 1.0f));
}

static void testTickWrap() {
    FakeInput in;
    mics5524_param_t p(10000.0f);
    p.warmUpMs = 60000;
    Mics5524 gas(in, p);
    const uint32_t t0 = 0xFFFFFFFFu - 30000u;                // the warm-up straddles the wrap
    gas.enable(t0);
    in.set(500, t0 + 59999u);
    CHECK(gas.main(t0 + 59999u) == St::WarmingUp && gas.warmUpRemainingMs(t0 + 59999u) == 1);
    in.set(500, t0 + 60000u);
    CHECK(gas.main(t0 + 60000u) == St::Ok);
    // A sample from just before the wrap, read just after: 1.5 s old.
    in.set(500, 0xFFFFFFFFu - 500u);
    CHECK(gas.main(999u) == St::Ok);
    CHECK(gas.main(1500u) == St::Stale);
    // Much later, when nowMs - onMs has wrapped to under the warm-up: still warm.
    in.set(500, t0 + 10u);
    CHECK(gas.main(t0 + 10u) == St::Ok && gas.warmUpRemainingMs(t0 + 10u) == 0);
}

static void testCircuit() {
    FakeInput in;
    // A 10k/20k divider to a 3.3 V ADC (pin = Vout * 2/3) on a 10k load:
    // the load seen is 10k parallel 30k = 7.5k.
    mics5524_param_t p(7500.0f);
    p.inputScale = 1.5f;
    p.warmUpMs = 0;
    Mics5524 gas(in, p);
    gas.enable(0);
    in.set(1000, 0);                                         // 1.5 V at the sensor
    CHECK(gas.main(0) == St::Ok && near(gas.milliVolts(), 1500.0f, 0.01f));
    CHECK(near(gas.rsOhms(), 7500.0f * 3500 / 1500, 0.5f));
    // The supply as measured.
    CHECK(gas.setSupplyMv(4800.0f));
    CHECK(gas.main(1) == St::Ok && near(gas.rsOhms(), 7500.0f * 3300 / 1500, 0.5f));
    CHECK(!gas.setSupplyMv(NAN) && !gas.setSupplyMv(0) && !gas.setSupplyMv(10.0f));
    CHECK(gas.main(2) == St::Ok && near(gas.rsOhms(), 16500.0f, 0.5f));

    // Bad parameters: never a reading, and the heater still follows enable().
    FakeHeater h;
    const float bad[][3] = { {0, 5000, 1}, {-1, 5000, 1}, {NAN, 5000, 1}, {10000, 0, 1},
                             {10000, NAN, 1}, {10000, 5000, 0}, {10000, 5000, NAN}, {10000, 8, 1},
                             {819, 5000, 1} };   // under the datasheet's 820 ohm
    for (const auto& b : bad) {
        mics5524_param_t q(b[0]);
        q.supplyMv = b[1]; q.inputScale = b[2]; q.warmUpMs = 0; q.heater = &h;
        Mics5524 g(in, q);
        g.enable(0);
        CHECK(h.on && g.status() == St::BadConfig);
        CHECK(g.main(0) == St::BadConfig && isnan(g.rsOhms()) && isnan(g.milliVolts()) && !g.newData());
        g.disable();
        CHECK(!h.on && g.status() == St::Off);
    }
}

static void testCurve() {
    GasCurve c;
    CHECK(isnan(c.ppm(0.5f)));                               // no curve
    // Made-up line: ratio 0.8 at 10 ppm, 0.1 at 1000 ppm.
    CHECK(GasCurve::fromTwoPoints(0.8f, 10.0f, 0.1f, 1000.0f, c) && c.valid);
    CHECK(near(c.ppm(0.8f), 10.0f, 0.01f) && near(c.ppm(0.1f), 1000.0f, 1.0f));
    const float mid = sqrtf(0.8f * 0.1f);                    // halfway on a log axis: 100 ppm
    CHECK(near(c.ppm(mid), 100.0f, 0.1f));
    CHECK(isnan(c.ppm(0.81f)) && isnan(c.ppm(0.099f)) && isnan(c.ppm(NAN)));   // never extrapolated
    GasCurve same;                                           // the points in the other order: the same line
    CHECK(GasCurve::fromTwoPoints(0.1f, 1000.0f, 0.8f, 10.0f, same) && near(same.ppm(mid), 100.0f, 0.1f));
    CHECK(!GasCurve::fromTwoPoints(0.8f, 10, 0.8f, 1000, c) && !c.valid);
    CHECK(!GasCurve::fromTwoPoints(0.8f, 10, 0.1f, 10, c));
    CHECK(!GasCurve::fromTwoPoints(0, 10, 0.1f, 1000, c));
    CHECK(!GasCurve::fromTwoPoints(0.8f, -10, 0.1f, 1000, c));
    CHECK(!GasCurve::fromTwoPoints(NAN, 10, 0.1f, 1000, c));
    CHECK(!GasCurve::fromTwoPoints(0.8f, 10, INFINITY, 1000, c));

    // The datasheet's CO line at the points measured from its graph, and
    // its ends; AN4's ethanol line at its table's 0.35 -> 130 ppm.
    const GasCurve co = mics5524::coCurve();
    CHECK(co.valid && near(co.ppm(3.2977f), 1.06f, 0.02f) && near(co.ppm(0.5475f), 8.96f, 0.15f));
    CHECK(near(co.ppm(0.0914f), 75.4f, 1.5f) && near(co.ppm(0.0153f), 634.8f, 12.0f));
    CHECK(near(co.ppm(1.0f), 4.39f, 0.05f) && near(co.ppm(0.112f), 59.3f, 1.0f));
    CHECK(near(co.ppm(3.463f), 1.0f, 0.01f) && near(co.ppm(0.010444f), 1000.0f, 2.0f));
    CHECK(isnan(co.ppm(3.6f)) && isnan(co.ppm(0.0100f)));
    const GasCurve et = mics5524::ethanolBreathCurve();
    CHECK(et.valid && near(et.ppm(0.350f), 130.0f, 6.0f) && near(et.ppm(0.368f), 100.0f, 5.0f));
    CHECK(isnan(et.ppm(0.60f)) && isnan(et.ppm(0.22f)));

    // Through the driver: R0 from clean air, then gas pulls Rs down.
    GasCurve::fromTwoPoints(0.8f, 10.0f, 0.1f, 1000.0f, c);
    FakeInput in;
    mics5524_param_t p(10000.0f);
    p.warmUpMs = 0;
    Mics5524 gas(in, p);
    gas.enable(0);
    in.set(500, 0);
    CHECK(gas.main(0) == St::Ok && isnan(gas.ratio()) && isnan(gas.ppm(c)));   // no R0 yet
    CHECK(gas.calibrateCleanAir() && near(gas.ratio(), 1.0f, 1e-5f));
    CHECK(isnan(gas.ppm(c)));                                // clean air is off the curve's end
    in.set(2500, 10);                                        // Rs 10k: ratio 1/9
    CHECK(gas.main(10) == St::Ok && near(gas.ratio(), 1.0f / 9.0f, 1e-4f));
    const float expect = 10.0f * powf((1.0f / 9.0f) / 0.8f, logf(100.0f) / logf(0.125f));
    CHECK(near(gas.ppm(c), expect, expect * 1e-3f) && gas.ppm(c) > 700 && gas.ppm(c) < 1000);
    in.s.valid = false;
    CHECK(gas.main(20) == St::NoInput && isnan(gas.ppm(c)));
}

int main() {
    testLifeCycle();
    testFaults();
    testTickWrap();
    testCircuit();
    testCurve();
    printf("mics5524_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
