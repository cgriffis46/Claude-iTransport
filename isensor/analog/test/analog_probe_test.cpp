// Host test for analog::PhProbe and analog::EcProbe over a fake
// iAnalogInput: calibration (two-point pH, one-point EC with a zero),
// temperature compensation (pH slope by absolute temperature, EC to 25 C),
// readings that are NAN when uncalibrated, invalid, stale or out of range,
// tick rollover in the staleness test, and the TDS scale.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Ianalog/inc -I../iTransport/itransport/inc analog/test/analog_probe_test.cpp -o analog_probe_test
#include <math.h>
#include <stdio.h>
#include "PhProbe.h"
#include "EcProbe.h"

using namespace analog;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)
static bool near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

struct FakeInput : iAnalogInput {
    AnalogSample s;
    AnalogSample read() const override { return s; }
    void set(int32_t mv, uint32_t at) { s.milliVolts = mv; s.atMs = at; s.samples = 40; s.valid = true; }
};

static void testPh() {
    FakeInput in;
    PhProbe ph(in);
    in.set(1500, 100);
    CHECK(isnan(ph.update(100, 25.0f)));                    // not calibrated
    CHECK(near(ph.milliVolts(), 1500, 0.01f));               // but the raw reading is there

    // A board whose output rises as pH falls: 1500 mV at 7, 1677.5 at 4
    // (59.17 mV/pH), calibrated at 25 C.
    PhCalibration cal;
    CHECK(PhProbe::calibrate(1500, 7.0f, 1677.5f, 4.0f, 25.0f, cal));
    CHECK(cal.valid && near(cal.mvAtPh7, 1500, 0.01f) && near(cal.mvPerPh25, -59.1667f, 0.01f));
    ph.setCalibration(cal);
    CHECK(near(ph.update(100, 25.0f), 7.0f, 1e-4f));
    in.set(1677, 200);                                      // ~pH 4
    CHECK(near(ph.update(200, 25.0f), 4.0085f, 1e-3f));
    in.set(1263, 300);                                      // pH 11 at 25 C
    CHECK(near(ph.update(300, 25.0f), 11.0056f, 1e-3f));

    // Warmer water: a steeper slope, so the same offset from pH 7 is less pH.
    const float at35 = ph.update(300, 35.0f);
    const float expect = 7.0f + (1263 - 1500) / (-59.1667f * (35 + 273.15f) / 298.15f);
    CHECK(near(at35, expect, 1e-3f) && at35 < 11.0f && ph.compensated());
    CHECK(near(ph.update(300, NAN), 11.0056f, 1e-3f) && !ph.compensated());   // 25 C assumed

    // Calibrated at 15 C: the slope is brought back to 25 C.
    CHECK(PhProbe::calibrate(1500, 7.0f, 1671.56f, 4.0f, 15.0f, cal));
    CHECK(near(cal.mvPerPh25, -57.1867f * 298.15f / 288.15f, 0.01f));

    // Bad calibrations are refused.
    CHECK(!PhProbe::calibrate(1500, 7.0f, 1520, 6.5f, 25, cal) && !cal.valid);   // under 1 pH apart
    CHECK(!PhProbe::calibrate(1500, 7.0f, 1500, 4.0f, 25, cal));                 // no change
    CHECK(!PhProbe::calibrate(NAN, 7.0f, 1677, 4.0f, 25, cal));

    // Never optimistically valid.
    PhProbe::calibrate(1500, 7.0f, 1677.5f, 4.0f, 25.0f, cal);
    ph.setCalibration(cal);
    in.set(1500, 1000);
    CHECK(near(ph.update(3000, 25.0f), 7.0f, 1e-4f));      // 2 s old: still fresh
    CHECK(isnan(ph.update(3001, 25.0f)));                   // older: NAN
    in.s.valid = false;
    CHECK(isnan(ph.update(1000, 25.0f)));
    in.set(0, 1000);                                        // board unplugged: 0 mV is pH ~32
    CHECK(isnan(ph.update(1000, 25.0f)));
    // Across the 32 bit tick wrap.
    in.set(1500, 0xFFFFFF00u);
    CHECK(near(ph.update(0x00000100u, 25.0f), 7.0f, 1e-4f));
}

static void testEc() {
    FakeInput in;
    EcProbe ec(in);
    in.set(1000, 50);
    CHECK(isnan(ec.update(50, 25.0f)) && isnan(ec.tdsPpm()));

    // Zero at 20 mV; 1.413 mS/cm standard reads 1150 mV at 25 C.
    EcCalibration cal;
    CHECK(EcProbe::calibrate(1150, 1.413f, 25.0f, 20, cal));
    CHECK(cal.valid && near(cal.msPerCmPerMv, 1.413f / 1130.0f, 1e-7f));
    ec.setCalibration(cal);
    in.set(1150, 100);
    CHECK(near(ec.update(100, 25.0f), 1.413f, 1e-4f));
    CHECK(near(ec.tdsPpm(), 706.5f, 0.1f));                 // 500 scale
    in.set(2280, 100);                                      // twice the span
    CHECK(near(ec.update(100, 25.0f), 2.826f, 1e-3f));

    // The same water at 30 C reads 10 % higher; reported back at 25 C.
    in.set(static_cast<int32_t>(20 + 1130 * 1.10f + 0.5f), 100);
    CHECK(near(ec.update(100, 30.0f), 1.413f, 2e-3f) && ec.compensated());
    CHECK(near(ec.update(100, NAN), 1.413f * 1.10f, 2e-3f) && !ec.compensated());

    // Calibrated cold: the standard reads lower there, the gain comes out
    // the same.
    EcCalibration cold;
    CHECK(EcProbe::calibrate(20 + 1130 * 0.9f, 1.413f, 20.0f, 20, cold));
    CHECK(near(cold.msPerCmPerMv, cal.msPerCmPerMv, 1e-6f));

    // Dry probe: zero; a little under: zero; far under: a fault.
    in.set(20, 100);
    CHECK(near(ec.update(100, 25.0f), 0.0f, 1e-6f));
    in.set(-10, 100);
    CHECK(near(ec.update(100, 25.0f), 0.0f, 1e-6f));
    in.set(-100, 100);
    CHECK(isnan(ec.update(100, 25.0f)));

    // Stale or invalid input.
    in.set(1150, 100);
    CHECK(isnan(ec.update(2101, 25.0f)));
    in.s.valid = false;
    CHECK(isnan(ec.update(100, 25.0f)));

    // Refused calibrations.
    CHECK(!EcProbe::calibrate(20, 1.413f, 25, 20, cal) && !cal.valid);   // no span
    CHECK(!EcProbe::calibrate(1150, 0, 25, 20, cal));
    CHECK(!EcProbe::calibrate(1150, 1.413f, 25, NAN, cal));

    // The 700 scale.
    EcProbe ec7(in, 2000, 0.7f);
    EcProbe::calibrate(1150, 1.413f, 25.0f, 20, cal);
    ec7.setCalibration(cal);
    in.set(1150, 100);
    ec7.update(100, 25.0f);
    CHECK(near(ec7.tdsPpm(), 989.1f, 0.2f));
}

int main() {
    testPh();
    testEc();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
