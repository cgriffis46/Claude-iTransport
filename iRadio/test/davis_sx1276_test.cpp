/*
 * davis_sx1276_test.cpp
 *
 * Host test for davis_sx1276<TTransport>: the Davis receiver on a
 * simulated SX1276 in FSK mode (test/sim/SimDavisSx1276.h) and simulated
 * ISS stations on the real timing (test/sim/SimDavis.h). No hardware,
 * HAL or RTOS needed. IT is the itransport folder:
 *
 *   g++ -std=c++17 -Wall -Wextra -I../davis/inc -I../rfm69/inc -I../rfm95/inc -Isim -I$IT/inc \
 *       -I<isensor>/inc davis_sx1276_test.cpp ../davis/src/DavisProtocol.cpp \
 *       ../davis/src/DavisSchedule.cpp ../davis/src/DavisWeather.cpp $IT/src/BusTransport.cpp \
 *       $IT/src/SPITransport.cpp -o davis_sx1276_test
 */

#include <cmath>
#include <cstdio>
#include <vector>
#include "SimDavisSx1276.h"
#include "davis_sx1276.h"
#include "DavisWeather.h"

using namespace DAVIS;
namespace fsk = sx1276::fsk;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

template <typename TRadio>
struct World {
	sim::Sx1276Fsk& chip;
	TRadio& radio;
	std::vector<sim::Iss*> stations;
	uint32_t now;
	std::vector<DavisPacket> got;
	bool drain = true;

	World(sim::Sx1276Fsk& c, TRadio& r, uint32_t start) : chip(c), radio(r), now(start) {}

	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++now) {
			chip.now = now;
			for (sim::Iss* s : stations) s->tick(now, chip);
			radio.main(now);
			radio.main(now);
			DavisPacket p;
			while (drain && radio.readPacket(p)) got.push_back(p);
		}
	}
	uint32_t runUntilSynced(uint8_t id, uint32_t limitMs) {
		const uint32_t start = now;
		while (!radio.schedule().station(id).synced && now - start < limitMs) run(100);
		return now - start;
	}
};

typedef davis_sx1276<sim::SxBus> RadioBus;

static uint32_t frfOf(davis_band_t band, uint8_t ch) {
	const uint8_t* f = bandFrf(band, ch);
	return ((uint32_t)f[0] << 16) | ((uint32_t)f[1] << 8) | f[2];
}

static void configuration() {
	std::printf("davis_sx1276<sim::SxBus>: start-up\n");
	{
		sim::Sx1276Fsk chip;
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(100);
		check(radio.ready(), "version checked, configured, calibrated, mode and sync word read back");
		check(chip.davisConfigured(), "FSK, HF port: 19.2 kb/s, 9.8 kHz, sync CB 89, 10 byte fixed packets, no CRC");
		check((chip.opMode() & (fsk::kOpLoRa | fsk::kOpLowFreq)) == 0, "LowFrequencyModeOn (set at reset) cleared");
		check(chip.reg[fsk::kRegRxBw] == fsk::kBw25kHz && chip.reg[fsk::kRegAfcBw] == fsk::kBw50kHz, "25 kHz receive bandwidth, 50 kHz for AFC");
		check(chip.reg[fsk::kRegRxConfig] == 0x1E && chip.reg[fsk::kRegPreambleDetect] == 0xAA, "AFC and AGC on preamble detect; 2 byte preamble detector");
		check(chip.reg[fsk::kRegSyncConfig] == 0x51 && chip.reg[fsk::kRegPaRamp] == 0x49, "AutoRestartRxMode on; Gaussian BT 0.5");
		check(chip.reg[fsk::kRegRssiThresh] == 190, "RegRssiThresh -95 dBm (190)");
		check(chip.reg[fsk::kRegDioMapping1] == 0x0C, "DIO0 PayloadReady, DIO2 SyncAddress");
		check(chip.imageCals == 1 && chip.calFrf == frfOf(davis_band_us, davisMiddleChannel(davis_band_us)) && radio.stats().image_cals == 1,
			"image calibration once, at the US band's middle channel");
		check(chip.inRx() && chip.frf() == frfOf(davis_band_us, radio.schedule().discoveryChannel()), "receiving on the discovery channel");
	}
	{
		davis_sx1276_param_t wide = davis_sx1276_default_param();
		wide.wide_bandwidth = true;
		wide.rssi_threshold_dbm = -100;
		sim::Sx1276Fsk chip;
		RadioBus radio(wide, chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(100);
		check(chip.reg[fsk::kRegRxBw] == fsk::kBw50kHz && chip.reg[fsk::kRegAfcBw] == fsk::kBw100kHz
			&& chip.reg[fsk::kRegRssiThresh] == 200, "wide: 50 kHz (100 for AFC); threshold -100 dBm (200)");
	}
	{
		sim::Sx1276Fsk chip(true);				// left in LoRa by rfm95
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(100);
		check(radio.ready() && chip.isFsk() && chip.davisConfigured(), "a chip left in LoRa mode: put to sleep, switched to FSK");
	}
}

template <typename TTransport>
static void receive(const char* name, bool dio0, bool dio2) {
	std::printf("%s%s%s: receiving one ISS\n", name, dio0 ? ", DIO0" : "", dio2 ? ", DIO2" : (dio0 ? "" : ", polled"));
	sim::Sx1276Fsk chip;
	davis_sx1276_param_t param = davis_sx1276_default_param();
	param.dio0_interrupt = dio0;
	param.dio2_interrupt = dio2;
	davis_sx1276<TTransport> radio(param, chip);
	if (dio0) chip.dio0 = [&] { radio.onDio0(chip.now); };
	if (dio2) chip.dio2 = [&] { radio.onDio2(chip.now); };
	sim::Iss iss(0, davis_band_us, 37, 900);
	World<davis_sx1276<TTransport>> w(chip, radio, 0);
	w.stations.push_back(&iss);

	const uint32_t took = w.runUntilSynced(0, 300000);
	std::printf("        found after %.1f s\n", took / 1000.0);
	check(radio.schedule().station(0).synced && took <= 51 * 2563 + 3000, "found within one hop cycle");
	const size_t first = w.got.size();
	const uint32_t sent = iss.sent;
	const int reads = chip.flagReads;
	w.run(600000);
	const uint32_t n = (uint32_t)(w.got.size() - first);
	std::printf("        10 min: %u of %u packets, %d flag reads, %u RSSI read late\n", n, iss.sent - sent,
		chip.flagReads - reads, (unsigned)radio.stats().rssi_late);
	check(n == iss.sent - sent && radio.schedule().station(0).missed == 0, "10 minutes: every packet, none missed");
	check(chip.uncalibratedRx == 0 && chip.lostNotRestarted == 0, "every packet with the chain calibrated, the receiver always re-armed");
	if (dio0 && dio2) check(chip.flagReads - reads < 10000, "DIO0 and DIO2: flags read on the edges and every 100 ms");
	else if (!dio0) check(chip.flagReads - reads > 100000, "polled: flags read every 2 ms");

	if (w.got.empty()) {
		check(false, "packets received at all");
		return;
	}
	const DavisPacket& p = w.got.back();
	if (dio0 && !dio2) {
		check(radio.stats().rssi_late >= n && p.rssi == sim::Sx1276Fsk::kNoiseDbm,
			"DIO0 alone: the sync word goes by unseen, RSSI read after the packet (the noise), counted");
	} else {
		check(radio.stats().rssi_late == 0 && chip.signalReadsLate == 0, "RSSI read at SyncAddress, while the packet is on the air");
		check(p.rssi == -70 && p.feiHz == -20 * 15625 / 256, "-70 dBm, AFC -1220 Hz");
	}
	check(p.station == 0 && !p.viaRepeater && checkCrc(p.raw) == davis_crc_direct, "station 0, bits back in order, CRC good");
	bool channelsRight = true;
	for (size_t i = first + 1; i < w.got.size(); ++i)
		if (w.got[i].channel != (w.got[i - 1].channel + 1) % 51) channelsRight = false;
	check(channelsRight, "each packet one channel on from the last");
	bool timingRight = true;
	for (size_t i = first + 1; i < w.got.size(); ++i) {
		const uint32_t gap = w.got[i].rxMs - w.got[i - 1].rxMs;
		if (gap < 2560 || gap > 2565) timingRight = false;
	}
	check(timingRight, "2562.5 ms apart");
	DavisWeather wx(false);
	for (size_t i = first; i < w.got.size(); ++i) wx.update(w.got[i]);
	check(std::fabs(wx.temperatureF - 72.5f) < 0.01f && std::fabs(wx.humidity - 45.6f) < 0.01f && wx.windSpeedMph == 7,
		"decoded: 72.5 F, 45.6 %, 7 mph");
}

static void faults() {
	std::printf("davis_sx1276<sim::SxBus>: bad packets, outages, stations, band\n");
	{
		sim::Sx1276Fsk chip;
		RadioBus radio(davis_sx1276_default_param(), chip);
		sim::Iss iss(0, davis_band_us, 3, 500);
		World<RadioBus> w(chip, radio, 0);
		w.stations.push_back(&iss);
		w.runUntilSynced(0, 300000);
		w.run(10000);
		iss.corruptNext = true;
		const size_t before = w.got.size();
		for (int i = 0; i < 3000 && radio.stats().crc_errors == 0; ++i) w.run(1);
		w.run(5);
		check(radio.stats().crc_errors == 1 && w.got.size() == before, "a corrupted packet: counted, not delivered");
		w.run(30);
		check(radio.schedule().station(0).missed == 1 && radio.schedule().station(0).synced, "its slot missed, still synced");
		w.run(10000);
		check(w.got.size() >= before + 3, "the next ones come in");
		iss.on = false;
		w.run(160000);
		check(!radio.schedule().station(0).synced && radio.schedule().station(0).resyncs == 1, "silent 160 s: lost");
		iss.on = true;
		w.runUntilSynced(0, 300000);
		check(radio.schedule().station(0).synced && chip.lostNotRestarted == 0, "and found again");
	}
	{
		// An inactive station's packets on the discovery channel: ignored,
		// and the receiver restarted each time for the next one.
		sim::Sx1276Fsk chip;
		RadioBus radio(davis_sx1276_default_param(), chip);
		sim::Iss a(0, davis_band_us, 10, 400), b(2, davis_band_us, 30, 1100);
		World<RadioBus> w(chip, radio, 0);
		w.stations.push_back(&a);
		w.stations.push_back(&b);
		w.run(200000);
		bool only0 = true;
		for (const DavisPacket& p : w.got) if (p.station != 0) only0 = false;
		check(only0 && radio.schedule().station(0).synced, "station 2 not active: only station 0 delivered");
		radio.setStationActive(2, true);
		w.runUntilSynced(2, 300000);
		const uint32_t s0 = a.sent, s2 = b.sent;
		w.got.clear();
		w.run(300000);
		uint32_t g0 = 0, g2 = 0;
		for (const DavisPacket& p : w.got) (p.station == 0 ? g0 : g2)++;
		std::printf("        5 min: station 1 %u/%u, station 3 %u/%u\n", g0, a.sent - s0, g2, b.sent - s2);
		check(g0 * 100 >= (a.sent - s0) * 95 && g2 * 100 >= (b.sent - s2) * 95, "two stations: 95 % of each");
		check(chip.lostNotRestarted == 0, "never deaf for want of a restart");
	}
	{
		sim::Sx1276Fsk chip;
		chip.present = false;
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(50);
		check(!radio.ready() && radio.state() == dsx_error, "no radio: error");
		chip.present = true;
		w.run(1200);
		check(radio.ready() && chip.davisConfigured(), "radio back: configured by itself after the backoff");
	}
	{
		sim::Sx1276Fsk chip;
		chip.version = 0x24;					// an RFM69 on the bus
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(50);
		check(radio.state() == dsx_error && chip.writes == 0, "version 0x24 (an RFM69, not an SX1276): error, nothing written");
	}
	{
		sim::Sx1276Fsk chip;
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(50);
		chip.stuck = true;
		w.run(200);
		check(radio.state() == dsx_error, "a transfer that never lands: error at the 100 ms bus timeout");
		chip.stuck = false;
		w.run(1200);
		check(radio.ready() && chip.inRx(), "and back to receiving");
	}
	{
		sim::Sx1276Fsk chip;
		chip.calHangs = true;
		RadioBus radio(davis_sx1276_default_param(), chip);
		World<RadioBus> w(chip, radio, 0);
		w.run(150);
		check(radio.state() == dsx_error && !chip.inRx(), "an image calibration that never ends: error after 100 ms");
		chip.calHangs = false;
		chip.calRunning = false;
		w.run(1200);
		check(radio.ready() && chip.imageCals >= 1, "and calibrated on the retry");
	}
	{
		sim::Sx1276Fsk chip;
		RadioBus radio(davis_sx1276_default_param(), chip);
		sim::Iss iss(5, davis_band_eu, 1, 300);
		World<RadioBus> w(chip, radio, 0xFFFF8000u);	// the ms tick rolls over in 33 s
		w.stations.push_back(&iss);
		w.run(100);
		const int cals = chip.imageCals;
		radio.setBand(davis_band_eu);
		radio.setStationActive(0, false);
		radio.setStationActive(5, true);
		w.runUntilSynced(5, 60000);
		check(chip.imageCals == cals + 1 && chip.calFrf == frfOf(davis_band_eu, davisMiddleChannel(davis_band_eu)), "setBand(EU): calibrated again, at 868 MHz");
		w.got.clear();
		w.run(120000);
		check(radio.schedule().band() == davis_band_eu && radio.schedule().station(5).synced, "EU band, station 5 (transmitter 6)");
		check(radio.schedule().station(5).missed == 0 && w.got.size() >= 40 && chip.uncalibratedRx == 0,
			"across the tick rollover, nothing missed, all calibrated");
	}
}

struct FakeClock : public iClock {
	uint32_t tps;
	uint32_t trueMs = 0;
	explicit FakeClock(uint32_t ticksPerSecond) : tps(ticksPerSecond) {}
	uint32_t ticksPerSecond() const override { return tps; }
	uint32_t now() override { return (uint32_t)((uint64_t)trueMs * tps / 1000u); }
	uint32_t at16(uint32_t t16) const { return (uint32_t)((uint64_t)t16 * tps / 16000u); }
};

static void clocks() {
	std::printf("davis_sx1276 timed by the RTC, DIO0 latched by its timestamp unit\n");
	sim::Sx1276Fsk chip;
	davis_sx1276_param_t p = davis_sx1276_default_param();
	p.dio0_interrupt = true;
	p.dio2_interrupt = true;
	RadioBus radio(p, chip);
	FakeClock clock(32768);
	radio.setClock(&clock);
	sim::Iss iss(0, davis_band_us, 12, 1000);
	chip.dio0 = [&] { radio.onDio0At(clock.at16(iss.next16)); };
	chip.dio2 = [&] { radio.onDio2(chip.now); };
	std::vector<DavisPacket> got;
	for (uint32_t t = 0; t < 450000; ++t) {
		chip.now = t;
		clock.trueMs = t;
		iss.tick(t, chip);
		radio.main(t);
		radio.main(t);
		DavisPacket q;
		while (radio.readPacket(q)) if (t > 150000) got.push_back(q);
	}
	bool exact = got.size() > 100;
	for (size_t i = 1; i < got.size(); ++i)
		if (got[i].rxTicks - got[i - 1].rxTicks != 41u * 2048u) exact = false;
	check(exact && radio.schedule().station(0).missed == 0, "every packet, 83968 RTC ticks (2.5625 s) apart exactly");
	check(radio.schedule().ticksPerSecond() == 32768 && got.back().rssi == -70, "the schedule in the RTC's ticks; RSSI at the sync word");
}

int main() {
	configuration();
	receive<sim::SxBus>("davis_sx1276<sim::SxBus>", false, false);
	receive<sim::SxBus>("davis_sx1276<sim::SxBus>", true, true);
	receive<sim::SxBus>("davis_sx1276<sim::SxBus>", true, false);
	receive<sim::SxSpi>("davis_sx1276<sim::SxSpi> (the real SPITransport)", false, false);
	faults();
	clocks();
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
