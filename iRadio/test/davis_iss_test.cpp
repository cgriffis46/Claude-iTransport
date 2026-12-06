/*
 * davis_iss_test.cpp
 *
 * Host test for DavisIss: every packet type encoded and read back with
 * DavisProtocol's decode(), the "no sensor" values as VPTools'
 * AnemometerTX lists them, the VP2 sequence, the gust, the hop order and
 * the on-air frame bit by bit.
 *
 *   g++ -std=c++17 -Wall -Wextra -I../davis/inc davis_iss_test.cpp \
 *       ../davis/src/DavisProtocol.cpp ../davis/src/DavisIss.cpp -o davis_iss_test
 */

#include <cmath>
#include <cstdio>
#include <cstring>
#include "DavisProtocol.h"
#include "DavisIss.h"

using namespace DAVIS;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}
static bool near(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

static DavisReading roundTrip(uint8_t type, const IssSensors& s, uint8_t id = 2) {
	uint8_t d[6], raw[kPacketLen];
	encodeVp2(type, id, s, d);
	buildPacket(d, raw);
	DavisReading r;
	decode(raw, false, r);
	return r;
}

static IssSensors full() {
	IssSensors s = issNoSensors();
	s.anemometer = true;
	s.windMph = 12;
	s.windDirDeg = 225.0f;
	s.tempF = 68.4f;
	s.humidityPct = 54.3f;
	s.rainGauge = true;
	s.rainTips = 77;
	s.rainSecs = 300.0f;
	s.uvIndex = 3.4f;
	s.solarWm2 = 512.0f;
	return s;
}

static void noSensors() {
	std::printf("no sensors (VPTools' VP2_NO_SENSOR table)\n");
	const IssSensors s = issNoSensors();
	struct { uint8_t type; uint8_t b3, b4, b5; } t[] = {
		{DAVIS_MSG_UV, 0xFF, 0xC5, 0}, {DAVIS_MSG_RAINSECS, 0xFF, 0x71, 0}, {DAVIS_MSG_SOLAR, 0xFF, 0xC5, 0},
		{DAVIS_MSG_TEMP, 0xFF, 0xC1, 0}, {DAVIS_MSG_HUMIDITY, 0x00, 0x01, 0}, {DAVIS_MSG_RAIN, 0x80, 0x01, 0},
		{DAVIS_MSG_GUST, 0x00, 0x05, 0},
	};
	bool ok = true;
	for (auto& e : t) {
		uint8_t d[6];
		encodeVp2(e.type, 0, s, d);
		if (d[3] != e.b3 || d[4] != e.b4 || d[5] != e.b5 || d[1] != 0 || d[2] != 0) {
			std::printf("    type %X: %02X %02X %02X\n", e.type, d[3], d[4], d[5]);
			ok = false;
		}
	}
	check(ok, "every type carries VPTools' no-sensor bytes 3..5, wind bytes 0");
	IssSensors w = s;
	w.anemometer = true;
	w.windMph = 3;
	w.windDirDeg = 90;
	uint8_t d[6];
	encodeVp2(DAVIS_MSG_UV, 0, w, d);
	check(d[3] == 0xFF && d[4] == 0xC1 && d[1] == 3 && d[2] != 0, "UV missing, anemometer there: FF C1, the wind sent");
	{   // byte 4 bit 3, "digital sensor", on a temperature and a humidity: a
		// Vantage Vue console read them as an analog sensor's counts without it
		IssSensors t = issNoSensors();
		t.tempF = 50.0f;
		t.humidityPct = 30.0f;
		encodeVp2(DAVIS_MSG_TEMP, 0, t, d);
		check(d[3] == 0x1F && d[4] == 0x49, "50.0 F: 1F 49 (500 in tenths, bit 3 digital, bit 0)");
		encodeVp2(DAVIS_MSG_HUMIDITY, 0, t, d);
		check(d[3] == 0x2C && d[4] == 0x19, "30.0 %: 2C 19 (300 in tenths, bit 3 digital, bit 0)");
	}
	DavisReading r = roundTrip(DAVIS_MSG_TEMP, s);
	check(std::isnan(r.value) && std::isnan(r.windDirDeg) && r.windSpeedMph == 0, "decode: no temperature, no wind");
	r = roundTrip(DAVIS_MSG_UV, s);
	check(std::isnan(r.value), "decode: no UV");
	r = roundTrip(DAVIS_MSG_SOLAR, s);
	check(std::isnan(r.value), "decode: no solar");
	r = roundTrip(DAVIS_MSG_RAINSECS, s);
	check(std::isnan(r.value), "decode: no rain rate");
	r = roundTrip(DAVIS_MSG_RAIN, s);
	check(std::isnan(r.value), "decode: no rain counter");
	r = roundTrip(DAVIS_MSG_HUMIDITY, s);
	check(std::isnan(r.value), "decode: no humidity");
}

static void values() {
	std::printf("values round trip through decode()\n");
	IssSensors s = full();
	DavisReading r = roundTrip(DAVIS_MSG_TEMP, s, 5);
	check(r.station == 5 && r.type == DAVIS_MSG_TEMP && !r.batteryLow, "header: station 5, temperature");
	check(r.windSpeedMph == 12, "wind speed 12 mph");
	check(near(r.windDirDeg, 225.0f, 1.0f), "wind direction 225 within a step (1.34 deg)");
	check(near(r.value, 68.4f, 0.1f), "temperature 68.4 F (the flag nibble adds < 0.1)");
	bool ok = true;
	for (float t = -40.0f; t <= 150.0f; t += 0.7f) {
		s.tempF = t;
		r = roundTrip(DAVIS_MSG_TEMP, s);
		const float want = (t > -1.65f && t < -0.05f) ? -1.7f : t;
		if (!near(r.value, want, 0.1f)) { std::printf("    %.2f -> %.2f\n", t, r.value); ok = false; }
	}
	check(ok, "temperature -40..150 F, tenths (-1.6..-0.1 go out as -1.7: 0xFF is no sensor)");
	s = full();
	ok = true;
	for (float h = 1.0f; h <= 100.0f; h += 0.3f) {
		s.humidityPct = h;
		r = roundTrip(DAVIS_MSG_HUMIDITY, s);
		if (!near(r.value, h, 0.051f)) ok = false;
	}
	check(ok, "humidity 1..100 %, tenths");
	ok = true;
	for (float u = 0.0f; u <= 16.0f; u += 0.13f) {
		s.uvIndex = u;
		r = roundTrip(DAVIS_MSG_UV, s);
		if (!near(r.value, u, 0.011f)) ok = false;
	}
	check(ok, "UV 0..16, 1/50 steps");
	ok = true;
	for (float w = 0.0f; w <= 1700.0f; w += 13.0f) {
		s.solarWm2 = w;
		r = roundTrip(DAVIS_MSG_SOLAR, s);
		if (!near(r.value, w, 0.9f)) ok = false;
	}
	check(ok, "solar 0..1700 W/m2, 1.76 steps");
	ok = true;
	for (int t = 0; t < 200; ++t) {
		s.rainTips = (uint8_t)t;
		r = roundTrip(DAVIS_MSG_RAIN, s);
		if (r.value != (float)(t & 0x7F)) ok = false;
	}
	check(ok, "rain counter wraps at 128");
	ok = true;
	for (float sec = 1.0f; sec <= 1000.0f; sec *= 1.07f) {
		s.rainSecs = sec;
		r = roundTrip(DAVIS_MSG_RAINSECS, s);
		const float tol = sec < 64 ? 1.0f : 0.51f;   // decode() keeps whole seconds of the heavy form
		if (!near(r.value, sec, tol)) { std::printf("    %.2f -> %.2f\n", sec, r.value); ok = false; }
	}
	check(ok, "rain rate: seconds between tips, heavy (<64 s) and light forms");
	s.rainSecs = NAN;
	r = roundTrip(DAVIS_MSG_RAINSECS, s);
	check(std::isnan(r.value), "no rain now: 0x3FF");
	s = full();
	s.batteryLow = true;
	r = roundTrip(DAVIS_MSG_RAIN, s);
	check(r.batteryLow, "battery low bit");
	ok = true;
	for (float d = 0; d < 360.0f; d += 1.0f) {
		s.windDirDeg = d;
		r = roundTrip(DAVIS_MSG_RAIN, s);
		const float top = 9.0f + 254.0f * 342.0f / 255.0f;   // byte 2 = 255
		float want = d < 9.0f ? 9.0f : (d > top ? top : d);
		if (!near(r.windDirDeg, want, 0.7f)) { std::printf("    %.0f -> %.1f\n", d, r.windDirDeg); ok = false; }
	}
	check(ok, "wind direction 9..349.7 deg within half a step (VP2's byte 2 range)");
}

static void sequence() {
	std::printf("transmitter: sequence, hops, gust\n");
	IssTransmitter tx;
	tx.begin(1, davis_band_us, 0);
	IssSensors s = full();
	uint8_t raw[kPacketLen], ch = 0;
	bool ok = true, crcOk = true, hops = true;
	int counts[16] = {0};
	for (int i = 0; i < 2 * kVp2SeqLen; ++i) {
		tx.next(s, raw, &ch);
		const uint8_t type = (uint8_t)(raw[0] >> 4);
		++counts[type];
		if (type != vp2SeqType((uint8_t)i)) ok = false;
		if ((raw[0] & 7) != 1) ok = false;
		if (checkCrc(raw) != davis_crc_direct || raw[8] != 0xFF || raw[9] != 0xFF) crcOk = false;
		if (ch != (uint8_t)(i % 51)) hops = false;
	}
	check(ok, "types follow VP2's 20-packet sequence, station id in byte 0");
	check(counts[DAVIS_MSG_TEMP] == 10 && counts[DAVIS_MSG_RAIN] == 10 && counts[DAVIS_MSG_RAINSECS] == 10 &&
	      counts[DAVIS_MSG_HUMIDITY] == 4 && counts[DAVIS_MSG_UV] == 2 && counts[DAVIS_MSG_GUST] == 2 &&
	      counts[DAVIS_MSG_SOLAR] == 2, "per 20: temp 5, rain 5, rate 5, humidity 2, UV, gust, solar 1");
	check(crcOk, "every packet's CRC checks (direct), FF FF after it");
	check(hops, "one channel on per packet, from the first");
	for (int i = 0; i < 60; ++i) tx.next(s, raw, &ch);
	check(tx.channel() == (100 % 51), "the hop wraps at 51");

	// Gust: a 30 mph gust from the east in one period; then calm.
	tx.begin(0, davis_band_us);
	auto run = [&](int packets, uint8_t mph, float dir, uint8_t* lastGust) {
		IssSensors w = full();
		w.windMph = mph;
		w.windDirDeg = dir;
		for (int i = 0; i < packets; ++i) {
			tx.next(w, raw, &ch);
			if ((raw[0] >> 4) == DAVIS_MSG_GUST) std::memcpy(lastGust, raw, kPacketLen);
		}
	};
	uint8_t g[kPacketLen] = {0};
	run(3, 5, 180, g);
	run(1, 30, 90, g);
	run(16, 5, 180, g);      // through the first gust packet (index 7)
	DavisReading r;
	decode(g, false, r);
	check(r.type == DAVIS_MSG_GUST && r.value == 30 && r.gustIndex == 0, "gust packet: 30 mph, this period");
	const uint8_t dir16 = (uint8_t)((encodeWindDir(90) + 8u) >> 4 & 0x0F);
	check((g[5] & 0x0F) == dir16, "gust direction in 16 sectors");
	run(20 * 4, 5, 180, g);
	decode(g, false, r);
	check(r.value == 30 && r.gustIndex == 4, "four periods later: still 30, age 4");
	run(20 * 6, 5, 180, g);
	decode(g, false, r);
	check(r.value == 5, "ten periods later: gone, the wind of now");
}

static uint8_t bitAt(const uint8_t* b, unsigned i) { return (uint8_t)((b[i >> 3] >> (7 - (i & 7))) & 1); }

static void frame() {
	std::printf("on-air frame\n");
	IssTransmitter tx;
	tx.begin(3, davis_band_us);
	uint8_t raw[kPacketLen], ch;
	tx.next(full(), raw, &ch);
	uint8_t f[24];
	const uint8_t n = buildAirFrame(raw, 18, f, sizeof f);
	check(n == 19, "18 + 32 + 16 + 80 bits: 19 bytes (VPTools' Davis framing)");
	bool ok = true;
	for (unsigned i = 0; i < 18; ++i) if (!bitAt(f, i)) ok = false;
	check(ok, "18 bits of '1' lead");
	ok = true;
	for (unsigned i = 0; i < 32; ++i) if (bitAt(f, 18 + i) != ((i & 1) ? 0 : 1)) ok = false;
	check(ok, "32 bits of 1010...");
	uint8_t sync[2] = {0, 0};
	for (unsigned i = 0; i < 16; ++i) sync[i / 8] = (uint8_t)(sync[i / 8] << 1 | bitAt(f, 50 + i));
	check(sync[0] == 0xCB && sync[1] == 0x89, "sync word CB 89");
	ok = true;
	for (unsigned b = 0; b < kPacketLen; ++b) {
		uint8_t v = 0;
		for (unsigned i = 0; i < 8; ++i) v = (uint8_t)(v | bitAt(f, 66 + b * 8 + i) << i);   // LSB first
		if (v != raw[b]) ok = false;
	}
	check(ok, "the ten bytes least significant bit first");
	ok = true;
	for (unsigned i = 146; i < 152; ++i) if (!bitAt(f, i)) ok = false;
	check(ok, "'1' trailer to the byte");
	check(buildAirFrame(raw, 18, f, 18) == 0, "too small a buffer: 0");
	check(buildAirFrame(raw, 10, f, sizeof f) == 18, "10 lead bits (the SPIRIT1 sends 8 in its sync byte): 18 bytes");
}

int main() {
	noSensors();
	values();
	sequence();
	frame();
	std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
	return g_failures ? 1 : 0;
}
