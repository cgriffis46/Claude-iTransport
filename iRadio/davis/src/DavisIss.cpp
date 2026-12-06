#include "DavisIss.h"

namespace DAVIS {

static bool isNan(float f) { return f != f; }

static const uint8_t kSeq[kVp2SeqLen] = {
	DAVIS_MSG_TEMP, DAVIS_MSG_RAIN, DAVIS_MSG_RAINSECS, DAVIS_MSG_UV,
	DAVIS_MSG_TEMP, DAVIS_MSG_RAIN, DAVIS_MSG_RAINSECS, DAVIS_MSG_GUST,
	DAVIS_MSG_TEMP, DAVIS_MSG_RAIN, DAVIS_MSG_RAINSECS, DAVIS_MSG_HUMIDITY,
	DAVIS_MSG_TEMP, DAVIS_MSG_RAIN, DAVIS_MSG_RAINSECS, DAVIS_MSG_HUMIDITY,
	DAVIS_MSG_TEMP, DAVIS_MSG_RAIN, DAVIS_MSG_RAINSECS, DAVIS_MSG_SOLAR,
};

uint8_t vp2SeqType(uint8_t index) { return kSeq[index % kVp2SeqLen]; }

IssSensors issNoSensors() {
	IssSensors s;
	const float nan = __builtin_nanf("");
	s.anemometer = false;
	s.windMph = 0;
	s.windDirDeg = nan;
	s.tempF = nan;
	s.humidityPct = nan;
	s.rainGauge = false;
	s.rainTips = 0;
	s.rainSecs = nan;
	s.uvIndex = nan;
	s.solarWm2 = nan;
	s.batteryLow = false;
	return s;
}

static int32_t roundToInt(float f) { return (int32_t)(f < 0 ? f - 0.5f : f + 0.5f); }

uint8_t encodeWindDir(float deg) {
	if (isNan(deg)) return 0;
	while (deg >= 360.0f) deg -= 360.0f;
	while (deg < 0.0f) deg += 360.0f;
	int32_t b = 1 + roundToInt((deg - 9.0f) * 255.0f / 342.0f);
	if (b < 1) b = 1;
	if (b > 255) b = 255;
	return (uint8_t)b;
}

// Byte 4's wind bits: bit 0 always set; bit 2 "no anemometer", which an
// ISS with nothing connected sets only in its UV, solar and gust packets
// (VPTools' table: temperature C1, humidity and rain 01, rain rate 71).
// The direction's ninth bit (bit 1) stays 0: byte 2 carries what decode()
// reads.
static uint8_t windBits(uint8_t type, const IssSensors& s) {
	const bool flagged = type == DAVIS_MSG_UV || type == DAVIS_MSG_SOLAR || type == DAVIS_MSG_GUST;
	return (uint8_t)(0x01 | (!s.anemometer && flagged ? 0x04 : 0));
}

// Byte 4 bit 3 in temperature and humidity packets: a digital sensor,
// the value in tenths. Clear, a console takes the value as an analog
// sensor's ADC count: a Vantage Vue console showed 164/134/116 F for
// 30/50/70 F sent and 96/89/83 % for 20/40/60 % (2026-12-06). The bit's
// meaning is weewx-meteostick's (from memory; its source not read here).
static constexpr uint8_t kDigitalSensor = 0x08;

void encodeVp2(uint8_t type, uint8_t id, const IssSensors& s, uint8_t d[6]) {
	d[0] = (uint8_t)((type << 4) | (s.batteryLow ? 0x08 : 0) | (id & 7));
	d[1] = s.anemometer ? s.windMph : 0;
	d[2] = s.anemometer ? encodeWindDir(s.windDirDeg) : 0;
	if (s.anemometer && d[2] == 0) d[2] = 1;
	d[3] = d[4] = d[5] = 0;
	const uint8_t wb = windBits(type, s);
	switch (type) {
	case DAVIS_MSG_TEMP:
		if (isNan(s.tempF)) { d[3] = 0xFF; d[4] = (uint8_t)(0xC0 | wb); break; }
		{
			int32_t t = roundToInt(s.tempF * 10.0f);       // tenths of a degree, 12 bits signed
			if (t > 2047) t = 2047;
			if (t < -2048) t = -2048;
			// 0xFF in byte 3 means "no sensor": -1.6..-0.1 F would send it,
			// so they go out as -1.7 F.
			if (t >= -16 && t <= -1) t = -17;
			const uint16_t v = (uint16_t)((uint16_t)t << 4);
			d[3] = (uint8_t)(v >> 8);
			d[4] = (uint8_t)((v & 0xF0) | kDigitalSensor | wb);
		}
		break;
	case DAVIS_MSG_HUMIDITY: {
		int32_t h = isNan(s.humidityPct) ? 0 : roundToInt(s.humidityPct * 10.0f);
		if (h < 0) h = 0;
		if (h > 1000) h = 1000;
		if (!isNan(s.humidityPct) && h == 0) h = 1;      // 0 means "no sensor"
		d[3] = (uint8_t)(h & 0xFF);
		d[4] = (uint8_t)(((h >> 8) & 0x0F) << 4 | (h ? kDigitalSensor : 0) | wb);   // 00 01: no sensor (VPTools)
		break;
	}
	case DAVIS_MSG_UV:
	case DAVIS_MSG_SOLAR: {
		const float v = type == DAVIS_MSG_UV ? s.uvIndex : s.solarWm2;
		int32_t r = 0x3FF;
		if (!isNan(v)) {
			r = type == DAVIS_MSG_UV ? roundToInt(v * 50.0f) : roundToInt(v / 1.757936f);
			if (r < 0) r = 0;
			if (r > 0x3FD) r = 0x3FD;                    // 0x3FE/0x3FF read as no sensor
		}
		d[3] = (uint8_t)(r >> 2);
		d[4] = (uint8_t)(((r & 3) << 6) | wb);
		break;
	}
	case DAVIS_MSG_RAINSECS: {
		if (!s.rainGauge || isNan(s.rainSecs) || s.rainSecs < 0) {
			d[3] = 0xFF;
			d[4] = (uint8_t)(0x70 | wb);                  // 0x3FF, light form: no rain
			break;
		}
		int32_t secs = roundToInt(s.rainSecs);
		if (secs < 64) {                                  // heavy: sixteenths of a second
			int32_t v = roundToInt(s.rainSecs * 16.0f);
			if (v < 1) v = 1;
			if (v > 1023) v = 1023;
			d[3] = (uint8_t)(v & 0xFF);
			d[4] = (uint8_t)(((v >> 8) & 3) << 4 | wb);
		} else {
			if (secs > 1022) secs = 1022;
			d[3] = (uint8_t)(secs & 0xFF);
			d[4] = (uint8_t)(0x40 | ((secs >> 8) & 3) << 4 | wb);
		}
		break;
	}
	case DAVIS_MSG_RAIN:
		d[3] = s.rainGauge ? (uint8_t)(s.rainTips & 0x7F) : 0x80;
		d[4] = wb;
		break;
	case DAVIS_MSG_GUST:
		d[4] = wb;                                        // bytes 3 and 5: IssTransmitter
		break;
	default:
		break;
	}
}

uint8_t buildAirFrame(const uint8_t raw[kPacketLen], uint8_t leadBits, uint8_t* out, uint8_t cap) {
	const uint16_t bits = (uint16_t)(leadBits + 32u + 16u + 8u * kPacketLen);
	const uint8_t bytes = (uint8_t)((bits + 7u) / 8u);
	if (bytes > cap) return 0;
	for (uint8_t i = 0; i < bytes; ++i) out[i] = 0xFF;
	uint16_t pos = leadBits;
	auto put = [&](uint8_t b) {
		for (int i = 7; i >= 0; --i, ++pos) {
			const uint8_t mask = (uint8_t)(0x80 >> (pos & 7));
			if ((b >> i) & 1) out[pos >> 3] |= mask;
			else out[pos >> 3] = (uint8_t)(out[pos >> 3] & ~mask);
		}
	};
	for (uint8_t i = 0; i < 4; ++i) put(0xAA);
	put(0xCB);
	put(0x89);
	for (uint8_t i = 0; i < kPacketLen; ++i) put(reverseBits(raw[i]));
	return bytes;
}

void IssTransmitter::begin(uint8_t id, davis_band_t band, uint8_t firstChannel) {
	_id = (uint8_t)(id & 7);
	_band = band;
	_channel = (uint8_t)(firstChannel % bandChannels(band));
	_seq = 0;
	_sent = 0;
	_gustCur = 0;
	for (uint8_t i = 0; i < kGustPeriods; ++i) _gustMax[i] = _gustDir[i] = 0;
}

void IssTransmitter::next(const IssSensors& s, uint8_t raw[kPacketLen], uint8_t* channel) {
	const uint8_t type = vp2SeqType(_seq);
	uint8_t d[6];
	encodeVp2(type, _id, s, d);

	// The gust: this packet's wind counts in the running period.
	if (s.anemometer) {
		const uint8_t dir16 = (uint8_t)(((d[2] + 8u) >> 4) & 0x0F);
		if (s.windMph >= _gustMax[_gustCur]) {
			_gustMax[_gustCur] = s.windMph;
			_gustDir[_gustCur] = dir16;
		}
	}
	if (type == DAVIS_MSG_GUST) {
		if (s.anemometer) {
			uint8_t best = _gustCur, bestAge = 0;
			for (uint8_t age = 1; age < kGustPeriods; ++age) {
				const uint8_t k = (uint8_t)((_gustCur + kGustPeriods - age) % kGustPeriods);
				if (_gustMax[k] > _gustMax[best]) { best = k; bestAge = age; }
			}
			d[3] = _gustMax[best];
			d[4] = windBits(type, s);
			d[5] = (uint8_t)((bestAge << 4) | _gustDir[best]);
		}
		_gustCur = (uint8_t)((_gustCur + 1) % kGustPeriods);
		_gustMax[_gustCur] = _gustDir[_gustCur] = 0;
	}

	buildPacket(d, raw);
	if (channel) *channel = _channel;
	_channel = (uint8_t)((_channel + 1) % bandChannels(_band));
	_seq = (uint8_t)((_seq + 1) % kVp2SeqLen);
	++_sent;
}

} /* namespace DAVIS */
