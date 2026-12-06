/*
 * davis_iss_e2e_test.cpp
 *
 * The simulated ISS end to end: IssSender and IssTransmitter
 * (DavisIssSender.h, DavisIss.h) through spirit1<> to a simulated SPIRIT1
 * (sim/SimSpirit1.h), its packets put on the air and heard by this
 * repository's Davis receiver, davis_rfm69<> on the simulated RFM69
 * (sim/SimDavis.h). The receiver must find the station, follow its hops
 * for good, and decode what it was told to send.
 *
 * The air between them (here, not in either simulator): the SPIRIT1's
 * packet is taken as FSK bits, MSB first: its preamble (0xAA bytes,
 * assumed), its sync bytes, then the FIFO. The RFM69 hears it if the
 * carrier is within 2 kHz of the channel it is tuned to (the frequency
 * error goes to its FEI), the bit rate within 1 % of 19.2 kb/s and the
 * deviation 8-12 kHz, and finds 16 bits of 1010 preamble, then CB 89,
 * then takes the 80 bits after as its packet (LSB first on the air, as
 * Davis sends). None of that is checked against a real console here:
 * it is what DavisIss.h's sources say a Davis receiver needs.
 *
 * g++ -std=c++17 -Wall -Wextra -I../davis/inc -I../rfm69/inc -I../spirit1/inc -Isim -I../../isensor/inc -I../../iTransport/itransport/inc davis_iss_e2e_test.cpp ../davis/src/Davis{Protocol,Schedule,Weather,Iss}.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SPITransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o davis_iss_e2e_test
 */
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "SimDavis.h"
#include "SimSpirit1.h"
#include "davis_rfm69.h"
#include "DavisWeather.h"
#include "DavisIssSender.h"
#include "spirit1.h"

using namespace DAVIS;

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

typedef spirit1<sim::Spirit1Bus> Radio;

// The SPIRIT1 set up as the L475 firmware sets it.
static spirit1_param_t issRadioParam(spirit::iPins* pins, uint32_t fdevHz = 9900) {
	spirit1_param_t p = spirit1_default_param(pins);
	p.baseHz = channelHz(davis_band_us, 0);
	p.bitRate = 19200;
	p.fdevHz = fdevHz;
	p.chFltHz = 100000;
	p.mod = spirit::Mod::Fsk;
	p.powerDbm = 11.6f;
	p.preambleBytes = 1;
	p.syncBytes = 1;
	p.syncWord = 0xFF000000;   // SYNC1 = 0xFF: 8 more bits of '1'
	p.payloadLen = 18;         // buildAirFrame(raw, 10)
	return p;
}

// ---- the air ----
struct Air {
	sim::Rfm69& rx;
	davis_band_t band;
	int rssi = -60;
	int heard = 0, offFrequency = 0, wrongModem = 0, noSync = 0;
	explicit Air(sim::Rfm69& r, davis_band_t b) : rx(r), band(b) {}

	void start(const sim::Spirit1::Packet& p) {
		// carrier: the channel it is nearest
		int best = -1;
		int32_t err = 0;
		for (uint8_t c = 0; c < bandChannels(band); ++c) {
			const int32_t e = (int32_t)p.freqHz - (int32_t)channelHz(band, c);
			if (std::abs(e) < 2000) { best = c; err = e; }
		}
		if (best < 0) { ++offFrequency; return; }
		if (std::abs((int32_t)p.bitRate - 19200) > 192 || p.fdevHz < 8000 || p.fdevHz > 12000 || p.mod != 0x00) {
			++wrongModem;
			return;
		}
		// the bits
		std::vector<uint8_t> bits;
		auto put = [&](uint8_t b) { for (int i = 7; i >= 0; --i) bits.push_back((uint8_t)((b >> i) & 1)); };
		for (int i = 0; i < p.preambleBytes; ++i) put(0xAA);
		for (int i = 4 - p.syncBytes; i < 4; ++i) put(p.sync[i]);   // SYNC4..1: the used ones are the last
		for (uint8_t b : p.data) put(b);
		// 16 bits of preamble, then CB 89
		static const uint8_t kSync[16] = {1,1,0,0,1,0,1,1, 1,0,0,0,1,0,0,1};
		size_t at = 0;
		bool found = false;
		for (size_t i = 16; i + 16 + 80 <= bits.size() && !found; ++i) {
			bool pre = true;
			for (size_t k = 0; k < 16 && pre; ++k) pre = bits[i - 16 + k] == (uint8_t)((k & 1) ? 0 : 1);
			bool sy = pre;
			for (size_t k = 0; k < 16 && sy; ++k) sy = bits[i + k] == kSync[k];
			if (sy) { found = true; at = i + 16; }
		}
		if (!found) { ++noSync; return; }
		uint8_t raw[kPacketLen];
		for (int j = 0; j < kPacketLen; ++j) {
			uint8_t b = 0;
			for (int k = 0; k < 8; ++k) b = (uint8_t)(b | (bits[at + 8 * j + k] << k));   // LSB first on the air
			raw[j] = b;
		}
		const uint8_t* f = bandFrf(band, (uint8_t)best);
		const uint32_t frf = ((uint32_t)f[0] << 16) | ((uint32_t)f[1] << 8) | f[2];
		rx.airStart(frf, raw, rssi, (int16_t)(err * 256 / 15625));   // FEI steps of 61.035 Hz
		++heard;
	}
	void end() { rx.airEnd(); }
};

struct World {
	sim::Spirit1 tchip;
	sim::Spirit1Pins pins{tchip};
	uint32_t fdev;
	Radio radio;
	IssTransmitter tx;
	IssSender<Radio> sender{radio, tx, 16000};   // ticks: sixteenths of a ms
	sim::Rfm69 rchip;
	davis_rfm69<sim::Bus> rx;
	Air air{rchip, davis_band_us};
	DavisWeather weather;
	std::vector<DavisPacket> got;
	uint32_t now = 0;
	uint32_t pollsPerMs = 4;

	World(uint8_t id, davis_param_t rp, uint32_t fdevHz = 9900)
		: fdev(fdevHz), radio(issRadioParam(&pins, fdevHz), tchip), rx(rp, rchip) {
		tx.begin(id, davis_band_us, 17);
		tchip.onTx = [this](const sim::Spirit1::Packet& p) { air.start(p); };
		tchip.onTxEnd = [this](const sim::Spirit1::Packet&) { air.end(); };
	}
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++now) {
			rchip.now = now;
			// the board: the radio and the sender, a few passes a ms (the
			// firmware's loop runs far more often)
			for (uint32_t k = 0; k < pollsPerMs; ++k) {
				for (int j = 0; j < 100; ++j) radio.main(now);
				sender.poll(now * 16u + k * 16u / pollsPerMs);
			}
			tchip.step(1000);
			rx.main(now);
			rx.main(now);
			DavisPacket p;
			while (rx.readPacket(p)) { got.push_back(p); weather.update(p); }
		}
	}
};

static IssSensors sensors() {
	IssSensors s = issNoSensors();
	s.anemometer = true;
	s.windMph = 12;
	s.windDirDeg = 225.0f;
	s.tempF = 68.4f;
	s.humidityPct = 55.3f;
	s.rainGauge = true;
	s.rainTips = 42;
	s.rainSecs = NAN;
	s.uvIndex = 3.2f;
	s.solarWm2 = 512.0f;
	return s;
}

static void heard(uint8_t id) {
	std::printf("station %u (transmitter %u): found and followed\n", id, id + 1);
	davis_param_t rp = davis_default_param();
	rp.active_stations = (uint8_t)(1u << id);
	World w(id, rp);
	w.sender.setSensors(sensors());
	w.run(50);
	CHECK(w.radio.ready());
	CHECK(w.rx.ready());
	w.sender.begin(w.now * 16u, 16u * 300u);

	uint32_t took = 0;
	while (!w.rx.schedule().station(id).synced && took < 300000) { w.run(100); took += 100; }
	std::printf("  found after %.1f s, %u packets sent\n", took / 1000.0, (unsigned)w.sender.stats().sent);
	CHECK(w.rx.schedule().station(id).synced);
	CHECK(took <= 51u * intervalSixteenths(id) / 16u + 5000u);
	CHECK(w.sender.interval() == intervalSixteenths(id));

	const size_t first = w.got.size();
	const uint32_t sent0 = w.sender.stats().sent;
	w.run(600000);   // 10 minutes
	const uint32_t sent = w.sender.stats().sent - sent0;
	const uint32_t n = (uint32_t)(w.got.size() - first);
	std::printf("  10 min: %u of %u packets heard, missed %u, late at most %.2f ms, %u skipped; air: %d off frequency, %d wrong modem, %d no sync\n",
		n, sent, (unsigned)w.rx.schedule().station(id).missed, w.sender.stats().maxLateTicks / 16.0,
		(unsigned)w.sender.stats().skipped, w.air.offFrequency, w.air.wrongModem, w.air.noSync);
	CHECK(sent >= 600000u * 16u / intervalSixteenths(id) - 1);
	CHECK(n + 1 >= sent);
	CHECK(w.rx.schedule().station(id).missed == 0);
	CHECK(w.sender.stats().skipped == 0 && w.sender.stats().loadFails == 0);
	CHECK(w.sender.stats().maxLateTicks <= 16u);   // a ms
	CHECK(w.air.offFrequency == 0 && w.air.wrongModem == 0 && w.air.noSync == 0);
	CHECK(w.rx.stats().crc_errors == 0);
	CHECK(w.radio.stats().faults == 0);
	CHECK(w.tchip.badCmds == 0);
	bool hops = true, crc = true, station = true;
	for (size_t i = first + 1; i < w.got.size(); ++i) {
		if (w.got[i].channel != (w.got[i - 1].channel + 1) % 51) hops = false;
		if (checkCrc(w.got[i].raw) != davis_crc_direct) crc = false;
		if (w.got[i].station != id) station = false;
	}
	CHECK(hops && crc && station);
	if (!w.got.empty()) CHECK(std::abs(w.got.back().feiHz) < 400);   // the SPIRIT1's synthesizer steps (64-130 Hz)

	// what the console would show
	std::printf("  weather: %.1f F, %.1f %%, wind %.0f mph from %.0f, gust %.0f, UV %.1f, solar %.0f, rain counter %u\n",
		w.weather.temperatureF, w.weather.humidity, w.weather.windSpeedMph, w.weather.windDirDeg,
		w.weather.windGustMph, w.weather.uvIndex, w.weather.solarWm2, (unsigned)w.weather.rainTips);
	CHECK(std::fabs(w.weather.temperatureF - 68.4f) < 0.06f);
	CHECK(std::fabs(w.weather.humidity - 55.3f) < 0.06f);
	CHECK(w.weather.windSpeedMph == 12.0f);
	CHECK(std::fabs(w.weather.windDirDeg - 225.0f) < 1.5f);
	CHECK(std::fabs(w.weather.uvIndex - 3.2f) < 0.03f);
	CHECK(std::fabs(w.weather.solarWm2 - 512.0f) < 2.0f);
	CHECK(w.weather.windGustMph == 12.0f);
	CHECK(w.weather.rainRateInHr == 0.0f);
}

// The receiver's radio is retuned by the receiver; a transmitter that
// misses packets (its radio failing for a while) must be picked up again.
static void outage() {
	std::printf("station 0: radio fault for 20 s, then back\n");
	davis_param_t rp = davis_default_param();
	World w(0, rp);
	w.sender.setSensors(sensors());
	w.run(50);
	w.sender.begin(w.now * 16u, 16u * 300u);
	uint32_t took = 0;
	while (!w.rx.schedule().station(0).synced && took < 300000) { w.run(100); took += 100; }
	CHECK(w.rx.schedule().station(0).synced);
	w.run(60000);
	w.tchip.refuse = true;           // the SPI bus refuses: the driver fails and restarts
	w.run(20000);
	w.tchip.refuse = false;
	const size_t before = w.got.size();
	w.run(120000);
	std::printf("  skipped %u, faults %u, heard %zu in the 2 min after\n", (unsigned)w.sender.stats().skipped,
		(unsigned)w.radio.stats().faults, w.got.size() - before);
	CHECK(w.sender.stats().skipped >= 5);
	CHECK(w.radio.stats().faults >= 1);
	CHECK(w.got.size() - before >= 120000u / 2563u - 3);
	bool hops = true;
	for (size_t i = before + 1; i < w.got.size(); ++i)
		if (w.got[i].channel != (w.got[i - 1].channel + 1) % 51) hops = false;
	CHECK(hops);
}

// A deviation a Davis receiver doesn't take (25 kHz): not heard.
static void negative() {
	std::printf("25 kHz deviation: not heard\n");
	World w(0, davis_default_param(), 25000);
	w.run(50);
	w.sender.begin(w.now * 16u, 16u * 300u);
	w.run(30000);
	CHECK(w.got.empty());
	CHECK(w.air.wrongModem > 5);
}

int main() {
	setvbuf(stdout, nullptr, _IONBF, 0);
	heard(0);
	heard(5);
	outage();
	negative();
	std::printf("davis_iss_e2e_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
