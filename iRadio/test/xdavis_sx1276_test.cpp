/*
 * xdavis_sx1276_test.cpp
 *
 * Host test for xdavis_sx1276: the SX1276 Davis receiver as a FreeRTOS
 * task (xdavis.h), with its packet queue, log, commands and the DIO0 and
 * DIO2 wake-ups, over test/stub's single threaded FreeRTOS, in which
 * time moves only while the task sleeps. The radio is
 * test/sim/SimDavisSx1276.h, the station SimDavis.h's. IT is the
 * itransport folder:
 *
 *   g++ -std=c++17 -Wall -Wextra -Istub -Isim -I../hw/freertos/inc -I../davis/inc -I../rfm69/inc \
 *       -I../rfm95/inc -I$IT/inc -I<isensor>/inc xdavis_sx1276_test.cpp ../davis/src/DavisProtocol.cpp \
 *       ../davis/src/DavisSchedule.cpp ../davis/src/DavisWeather.cpp $IT/src/BusTransport.cpp \
 *       $IT/src/SPITransport.cpp -o xdavis_sx1276_test
 */

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "SimDavisSx1276.h"
#include "xdavis_sx1276.h"
#include "DavisWeather.h"

using namespace DAVIS;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

struct Rig {
	sim::Sx1276Fsk chip;
	sim::Iss iss;
	xdavis_sx1276<sim::SxBus> radio;
	std::vector<DavisPacket> got;
	std::string log;
	std::vector<uint32_t> endTimes;

	Rig(const davis_sx1276_param_t& p, uint8_t issId = 0)
		: iss(issId, p.band, 21, 900), radio(p, chip) {
		stubrtos::tick() = 0;
		stubrtos::task() = stubrtos::Task{nullptr, nullptr, 0, nullptr, 0, 0};
		stubrtos::onTick() = [this](TickType_t t) { world(t); };
		chip.dio0 = [this, p] { endTimes.push_back(chip.now); if (p.dio0_interrupt) radio.onDio0FromISR(); };
		if (p.dio2_interrupt) chip.dio2 = [this] { radio.onDio2FromISR(); };
	}
	void world(uint32_t t) {
		chip.now = t;
		iss.tick(t, chip);
		DavisPacket p;
		while (radio.packets() && xQueueReceive(radio.packets(), &p, 0) == pdPASS) got.push_back(p);
		char buf[64];
		size_t n;
		while (radio.log() && (n = xStreamBufferReceive(radio.log(), buf, sizeof buf, 0)) > 0) log.append(buf, n);
	}
	void run(uint32_t ms) {
		const uint32_t end = stubrtos::tick() + ms;
		while ((int32_t)(stubrtos::tick() - end) < 0) radio.step();
	}
};

static void polled() {
	std::printf("xdavis_sx1276: polled, queue and log\n");
	Rig r(davis_sx1276_default_param());
	xdavis_config_t cfg;
	cfg.logBytes = 256;
	check(r.radio.start("davis", 512, tskIDLE_PRIORITY + 3, cfg), "start");
	r.run(140000);
	check(r.radio.schedule().station(0).synced, "found the station");
	const size_t first = r.got.size();
	const uint32_t sent = r.iss.sent;
	stubrtos::longestSleep() = 0;
	r.run(300000);
	const uint32_t n = (uint32_t)(r.got.size() - first);
	std::printf("        5 min: %u of %u packets, longest sleep %u ms\n", n, r.iss.sent - sent, stubrtos::longestSleep());
	check(n == r.iss.sent - sent && r.chip.uncalibratedRx == 0, "every packet through the queue");
	check(stubrtos::longestSleep() <= 2, "sleeps 2 ms at a time between reads of the flags");
	check(!r.got.empty() && r.got.back().rssi == -70 && r.radio.stats().rssi_late == 0, "RSSI from the sync word: -70 dBm");
	size_t lines = 0;
	for (char c : r.log) if (c == '\n') ++lines;
	check(lines == r.got.size(), "one log line per packet");
	DavisWeather wx(false);
	for (const DavisPacket& q : r.got) wx.update(q);
	check(std::fabs(wx.temperatureF - 72.5f) < 0.01f, "the consumer decodes 72.5 F");
}

static void interrupts() {
	std::printf("xdavis_sx1276: DIO0 and DIO2 interrupts\n");
	davis_sx1276_param_t p = davis_sx1276_default_param();
	p.dio0_interrupt = true;
	p.dio2_interrupt = true;
	Rig r(p);
	r.radio.start();
	r.run(140000);
	const int reads = r.chip.flagReads;
	const size_t first = r.got.size();
	stubrtos::longestSleep() = 0;
	r.run(300000);
	std::printf("        5 min: %u packets, %d flag reads, longest sleep %u ms\n",
		(unsigned)(r.got.size() - first), r.chip.flagReads - reads, stubrtos::longestSleep());
	check(r.got.size() - first >= 115 && r.radio.schedule().station(0).missed == 0, "every packet");
	check(r.chip.flagReads - reads < 6000 && stubrtos::longestSleep() >= 90, "flags read on the edges and every 100 ms; long sleeps");
	check(r.radio.stats().rssi_late == 0 && r.chip.signalReadsLate == 0 && r.got.back().rssi == -70,
		"DIO2 woke the task in time to read the RSSI on the air");
	bool exact = true;
	for (size_t i = first; i < r.got.size(); ++i) {
		bool found = false;
		for (uint32_t e : r.endTimes) if (e == r.got[i].rxMs) found = true;
		if (!found) exact = false;
	}
	check(exact, "rx time is the very ms the packet ended (DIO0)");
}

static void commands() {
	std::printf("xdavis_sx1276: commands\n");
	davis_sx1276_param_t p = davis_sx1276_default_param();
	p.active_stations = 0x00;
	Rig r(p, 3);
	r.radio.start();
	r.run(60000);
	check(r.got.empty(), "no station active: nothing");
	check(r.radio.postStationActive(3, true), "postStationActive(3)");
	r.run(160000);
	check(r.radio.schedule().station(3).synced && !r.got.empty() && r.got.back().station == 3, "station 3 (transmitter 4) found");
	const int cals = r.chip.imageCals;
	check(r.radio.postBand(davis_band_eu), "postBand(EU)");
	r.run(50);
	check(r.radio.schedule().band() == davis_band_eu && r.chip.imageCals == cals + 1, "band changed and calibrated for");
}

int main() {
	polled();
	interrupts();
	commands();
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
