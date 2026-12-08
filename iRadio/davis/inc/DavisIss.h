/*
 * DavisIss.h
 *
 *  The transmitting side of DavisProtocol.h: what a Vantage Pro2 ISS
 *  sends, as pure logic, for a board that pretends to be one (the
 *  B-L475E-IOT01A1's SPIRIT1, STM32_L475_Examples' l475_davis_iss). No radio,
 *  no RTOS.
 *
 *  Where the facts come from (not from Davis, which publishes none):
 *   - The packet layout, CRC and timing: DeKay's protocol notes, as
 *     DavisProtocol.h.
 *   - The VP2 type sequence (20 packets), the "no sensor" values, the
 *     wind bits in byte 4 (bit 0 always set, bit 1 the direction's
 *     ninth bit, bit 2 no anemometer), the gust packet and the on-air
 *     framing (18 bits of '1' lead, 32 bits of 0xAA preamble, the sync
 *     word, the packet, a '1' trailer): kobuki's VPTools AnemometerTX,
 *     which a Davis Envoy received (its README). Facts only; no code
 *     taken (VPTools is CC-BY-SA).
 *   - Temperature and humidity carry byte 4 bit 3, "digital sensor"
 *     (the value in tenths); without it a console reads an analog
 *     sensor's ADC count. weewx-meteostick's decoding, from memory; seen
 *     on a Vantage Vue console, which showed 164 F for 30 F without it.
 *   - Rain rate: below 64 s between tips the "heavy" form (byte 4 bit 6
 *     clear, sixteenths of a second), else seconds. DeKay's notes as
 *     DavisProtocol::decode() reads them; not checked on a console.
 *   - Wind direction: byte 2 written so that decode() gives the degrees
 *     back (9 + (b - 1) * 342 / 255, DeKay's VP2 formula). How a
 *     console maps it is not checked here.
 */
#ifndef DAVISISS_H_
#define DAVISISS_H_

#include <stdint.h>
#include "DavisProtocol.h"

namespace DAVIS {

// What the simulated station measures. NAN (or false) means the sensor
// isn't there, and the packet carries Davis's "no sensor" value.
struct IssSensors {
	bool    anemometer;     // false: no wind (bytes 1 and 2 zero, byte 4 bit 2)
	uint8_t windMph;        // raw, as the ISS counts it
	float   windDirDeg;     // 0..360
	float   tempF;
	float   humidityPct;
	bool    rainGauge;
	uint8_t rainTips;       // the bucket counter, 0..127, wraps (0.01" a tip)
	float   rainSecs;       // seconds between the last two tips; NAN: no rain now
	float   uvIndex;
	float   solarWm2;
	bool    batteryLow;
};

// A station with nothing connected.
IssSensors issNoSensors();

// The VP2 ISS's type sequence, 20 packets, repeated.
static constexpr uint8_t kVp2SeqLen = 20;
uint8_t vp2SeqType(uint8_t index);

// Byte 2 for a direction (1..255; 0 is "no anemometer").
uint8_t encodeWindDir(float deg);

// Bytes 0..5 of one packet of the given type (DAVIS_MSG_*), without the
// gust (byte 3..5 of a gust packet: see IssTransmitter).
void encodeVp2(uint8_t type, uint8_t id, const IssSensors& s, uint8_t out[6]);

// The on-air frame as an FSK radio sends it MSB first: leadBits of '1',
// 32 bits of 0xAA, 0xCB 0x89, the ten bytes bit-reversed (Davis sends
// least significant bit first), then '1' to the next whole byte. Returns
// the bytes written, 0 if cap is too small.
uint8_t buildAirFrame(const uint8_t raw[kPacketLen], uint8_t leadBits, uint8_t* out, uint8_t cap);

// The station: one packet each time next() is called, the types in the
// VP2 sequence, the channel one on in the band's hop table each time.
// The 10-minute gust is kept as an ISS keeps it: the highest wind of
// each 20-packet period, the gust packet carrying the highest of the
// last 10 periods, its age in periods and its direction in 16 sectors.
class IssTransmitter {
public:
	static constexpr uint8_t kGustPeriods = 10;

	// id 0..7 (the console's transmitter 1..8).
	void begin(uint8_t id, davis_band_t band, uint8_t firstChannel = 0);
	// The next packet (CRC included, 0xFF 0xFF after) and its channel.
	void next(const IssSensors& s, uint8_t raw[kPacketLen], uint8_t* channel);

	uint8_t id() const { return _id; }
	davis_band_t band() const { return _band; }
	uint8_t seqIndex() const { return _seq; }
	uint8_t channel() const { return _channel; }   // the channel of the next packet
	uint32_t sent() const { return _sent; }

private:
	uint8_t _id = 0;
	davis_band_t _band = davis_band_us;
	uint8_t _channel = 0;
	uint8_t _seq = 0;
	uint32_t _sent = 0;
	uint8_t _gustMax[kGustPeriods] = {0};
	uint8_t _gustDir[kGustPeriods] = {0};
	uint8_t _gustCur = 0;
};

} /* namespace DAVIS */

#endif /* DAVISISS_H_ */
