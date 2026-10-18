/*
 * sea_level_barometer_test.cpp
 *
 * Host test for isensor/inc/SeaLevelBarometer.h: the altimeter setting
 * and its inverse, against numbers from two independent implementations
 * of NOAA's formula, and the wrapper's offset and calibration.
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc sea_level_barometer_test.cpp -o sea_level_barometer_test
 *
 * Outside numbers (worked out in Python from the sources, 2026-10-18):
 *   WeeWX  src/weewx/uwxutils.py at 05fb9fd, TWxUtils.StationToAltimeter:
 *          'aaMADIS' (the same constants as here), 'aaNOAA' (k2 8.42288069e-5)
 *          and 'aaASOS' (in inHg and feet, without the 0.3 hPa)
 *   MetPy  src/metpy/calc/basic.py at 7910b5c, altimeter_to_station_pressure
 *          (n from its gas constant and g, T0 288 K)
 */

#include <cmath>
#include <cstdio>
#include "SeaLevelBarometer.h"

static int g_failures = 0;
static void check(bool ok, const char *what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}
static bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// A barometer to stand behind the wrapper
struct FakeBarometer : Barometer {
	float pa = NAN;
	float getPressure() const override { return pa; }
};

int main() {
	using namespace baro;

	std::printf("altimeter setting, against WeeWX's aaMADIS\n");
	{
		struct V { double hpa, m, madis, noaa, asos, metpyInverse; };
		const V v[] = {
			{948.08, 304.8, 982.982, 983.001, 983.382, 948.058},
			{1030.26, 0.0, 1029.960, 1029.960, 1030.353, 1030.260},
			{1030.26, 33.0, 1033.983, 1033.985, 1034.378, 1030.257},
			{1013.25, 100.0, 1025.017, 1025.023, 1025.413, 1013.242},
			{836.17, 1655.3, 1020.636, 1020.740, 1021.099, 836.060},
			{1000.0, 500.0, 1060.555, 1060.587, 1060.972, 999.961},
		};
		bool madis = true, noaa = true, asos = true, back = true, metpy = true;
		for (const V &x : v) {
			const double a = altimeterSettingPa((float)(x.hpa * 100), (float)x.m) / 100.0;
			const double p = stationFromAltimeterPa((float)(x.madis * 100), (float)x.m) / 100.0;
			madis = madis && near(a, x.madis, 0.002);
			noaa = noaa && near(a, x.noaa, 0.11);
			asos = asos && near(a, x.asos, 0.5) && a < x.asos;
			back = back && near(p, x.hpa, 0.002);
			metpy = metpy && near(p, x.metpyInverse, 0.12);
		}
		check(madis, "the same as WeeWX's aaMADIS, to 0.002 hPa (948.08 hPa at 304.8 m: 982.98)");
		check(noaa, "within 0.11 hPa of its aaNOAA (the same formula, k2 rounded differently)");
		check(asos, "0.4 hPa under its aaASOS, which has no 0.3 hPa term");
		check(back, "the inverse takes each back to its station pressure");
		check(metpy, "and agrees with MetPy's altimeter_to_station_pressure to 0.12 hPa");
		check(near(altimeterSettingPa(101325.0f, 0.0f), 101295.0f, 0.5f), "at sea level: the station pressure less 0.3 hPa");
	}

	std::printf("units and bad input\n");
	{
		check(near(paToInHg(101325.0f), 29.921f, 0.001f) && near(inHgToPa(30.0f), 101591.7f, 0.1f), "Pa <-> inHg (29.921 inHg standard)");
		check(std::isnan(altimeterSettingPa(NAN, 10.0f)) && std::isnan(altimeterSettingPa(100000.0f, NAN)), "NAN in, NAN out");
		check(std::isnan(altimeterSettingPa(30.0f, 0.0f)) && std::isnan(altimeterSettingPa(-5.0f, 0.0f)), "0.3 hPa or less: NAN");
		check(std::isnan(stationFromAltimeterPa(0.0f, 0.0f)) && std::isnan(stationFromAltimeterPa(10000.0f, 30000.0f)),
		      "an altimeter setting impossible at that elevation: NAN");
	}

	std::printf("SeaLevelBarometer\n");
	{
		FakeBarometer bme;
		SeaLevelBarometer b(bme, 35.0f);
		const Barometer &asBarometer = b;
		check(std::isnan(b.getPressure()) && std::isnan(b.stationPressure()), "NAN until the source has a reading");
		check(!b.calibrateTo(inHgToPa(30.54f)) && b.offset() == 0.0f, "no calibration without a reading");

		// The board on 2026-10-18: 1030.26 hPa at the sensor, weather.gov 30.54 inHg
		bme.pa = 103026.0f;
		std::printf("        1030.26 hPa at 35 m: %.3f inHg (weather.gov 30.54)\n", paToInHg(b.getPressure()));
		check(near(paToInHg(asBarometer.getPressure()), 30.54f, 0.005f), "at 35 m it reads weather.gov's 30.54 inHg, uncalibrated");
		check(b.rawPressure() == 103026.0f && b.stationPressure() == 103026.0f, "station and raw pressure the same with no offset");

		b.setElevation(30.0f);
		check(b.calibrateTo(inHgToPa(30.54f)), "calibrated to 30.54 inHg at 30 m");
		check(near(paToInHg(b.getPressure()), 30.54f, 0.0005f), "now it reads 30.54");
		std::printf("        offset %.1f Pa\n", b.offset());
		check(near(b.offset(), 59.0f, 3.0f), "the offset made up for the 5 m (about 0.6 hPa)");

		// The weather changes: 15 hPa lower. With the elevation right the
		// offset stays right.
		bme.pa = 103026.0f - 1500.0f;
		const double expect = altimeterSettingPa(103026.0f - 1500.0f + b.offset(), 30.0f);
		check(near(b.getPressure(), expect, 0.01) && near(b.getPressure(), inHgToPa(30.54f) - 1500.0f, 15.0f),
		      "a pressure change comes through about one for one");

		b.setOffset(0.0f);
		b.setElevation(0.0f);
		check(near(b.getPressure(), b.rawPressure() - 30.0f, 0.5f), "offset and elevation can be put back to zero");
		bme.pa = NAN;
		check(std::isnan(b.getPressure()), "NAN again when the source loses its reading");
	}

	std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "all passed", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
