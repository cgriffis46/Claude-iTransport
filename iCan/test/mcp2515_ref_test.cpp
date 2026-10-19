// mcp2515_ref_test: autowp's arduino-mcp2515 (MIT), an independent MCP2515
// driver, run against the simulated chip (test/sim/SimMcp2515.h) and
// talking to mcp2515<T> over the simulated bus. It checks the simulation
// against someone else's reading of the datasheet, and the two drivers
// against each other. Built only with -DMCP2515_REF_DIR=<arduino-mcp2515>
// (git clone https://github.com/autowp/arduino-mcp2515). From iCan/test, with R that folder:
//   g++ -std=gnu++17 -I$R -Iref -Isim -I../inc -I../mcp2515/inc -I../../iTransport/itransport/inc -I../../isensor/inc mcp2515_ref_test.cpp $R/mcp2515.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o mcp2515_ref_test

#include <cstdio>
#include <vector>
#include <functional>
#include "SimMcp2515.h"
#include "Arduino.h"
#include "SPI.h"
#include "mcp2515.h"      // arduino-mcp2515's (its folder comes first on the include path)
#include "../mcp2515/inc/mcp2515.h"

using namespace sim;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

int main() {
	CanBus bus;
	Mcp2515 ourChip(16000000), refChip(16000000);
	bus.attach(ourChip);
	bus.attach(refChip);
	g_refChip = &refChip;

	std::printf("arduino-mcp2515 on the simulated chip\n");
	MCP2515 ref(kRefCsPin);
	check(ref.reset() == MCP2515::ERROR_OK, "reset() succeeds (it checks nothing, but writes every filter and buffer)");
	check(ref.setBitrate(CAN_500KBPS, MCP_16MHZ) == MCP2515::ERROR_OK, "setBitrate(500k, 16 MHz): configuration mode reached");
	check(refChip.bitrate() == 500000, "its CNF values give 500 kbit/s in the simulation");
	check(ref.setNormalMode() == MCP2515::ERROR_OK && refChip.mode() == 0x00, "setNormalMode(): normal mode reached");

	mcp2515_param_t p = mcp2515_default_param(16000000);
	p.intPin = true;
	p.pollMs = 10;
	mcp2515<McpBus> ours(p, ourChip);
	ours.start(can::defaultConfig(500000));

	uint32_t now = 0;
	uint64_t us = 0;
	bool intWasLow = false;
	std::vector<can::Frame> ourGot;
	std::vector<can_frame> refGot;
	auto run = [&](uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			++now;
			for (int k = 0; k < 100; ++k) {
				us += 10;
				refChip.nowUs = us;
				bus.advance(us);
				ourChip.nowUs = us;
				const bool low = ourChip.intLow();
				if (low && !intWasLow) ours.onInt(now);
				intWasLow = low;
				ours.main(now);
			}
			can::Frame f;
			while (ours.receive(&f)) ourGot.push_back(f);
			can_frame rf;
			while (ref.readMessage(&rf) == MCP2515::ERROR_OK) refGot.push_back(rf);
		}
	};
	run(30);
	check(ours.state() == can::State::ErrorActive, "mcp2515<T> on the same bus");

	std::printf("arduino-mcp2515 -> mcp2515<T>\n");
	struct { uint32_t id; uint8_t dlc; } sends[] = {
		{0x123, 8}, {0x000, 0}, {0x7FF, 3}, {0x12345678 | CAN_EFF_FLAG, 8}, {0x1FFFFFFF | CAN_EFF_FLAG, 1},
		{0x321 | CAN_RTR_FLAG, 4}, {0x0ABCDEF | CAN_EFF_FLAG | CAN_RTR_FLAG, 2},
	};
	for (auto& s : sends) {
		can_frame f = {};
		f.can_id = s.id;
		f.can_dlc = s.dlc;
		for (int k = 0; k < 8; ++k) f.data[k] = (uint8_t)(s.id + k * 17);
		while (ref.sendMessage(&f) != MCP2515::ERROR_OK) run(1);
		run(2);
	}
	run(10);
	bool all = ourGot.size() == sizeof sends / sizeof sends[0];
	for (size_t i = 0; all && i < ourGot.size(); ++i) {
		const can::Frame& g = ourGot[i];
		const uint32_t id = sends[i].id & CAN_EFF_MASK;
		const bool ext = (sends[i].id & CAN_EFF_FLAG) != 0, rtr = (sends[i].id & CAN_RTR_FLAG) != 0;
		bool ok = g.id == (ext ? id : (id & CAN_SFF_MASK)) && g.extended == ext && g.rtr == rtr && g.dlc == sends[i].dlc;
		for (int k = 0; ok && !rtr && k < g.dlc; ++k) ok = g.data[k] == (uint8_t)(sends[i].id + k * 17);
		if (!ok) { all = false; std::printf("        frame %zu: id %x ext %d rtr %d dlc %u\n", i, (unsigned)g.id, g.extended, g.rtr, g.dlc); }
	}
	check(all, "standard, extended and remote frames, ids 0x000 to 0x1FFFFFFF, 0..8 bytes: all as sent");

	std::printf("mcp2515<T> -> arduino-mcp2515\n");
	std::vector<can::Frame> out;
	for (uint8_t i = 0; i <= 8; ++i) {
		uint8_t d[8];
		for (int k = 0; k < 8; ++k) d[k] = (uint8_t)(i * 13 + k);
		out.push_back(can::frame(i % 2 ? 0x1000000u + i : 0x400u + i, i % 2 != 0, d, i));
	}
	can::Frame r = can::frame(0x555, false, nullptr, 5);
	r.rtr = true;
	out.push_back(r);
	for (auto& f : out) { while (!ours.send(f)) run(1); run(1); }
	run(20);
	all = refGot.size() == out.size();
	for (size_t i = 0; all && i < out.size(); ++i) {
		const can_frame& g = refGot[i];
		const can::Frame& s = out[i];
		const uint32_t id = g.can_id & (s.extended ? CAN_EFF_MASK : CAN_SFF_MASK);
		bool ok = id == s.id && ((g.can_id & CAN_EFF_FLAG) != 0) == s.extended && ((g.can_id & CAN_RTR_FLAG) != 0) == s.rtr &&
		          g.can_dlc == s.dlc;
		for (int k = 0; ok && !s.rtr && k < s.dlc; ++k) ok = g.data[k] == s.data[k];
		if (!ok) { all = false; std::printf("        frame %zu: id %x dlc %u\n", i, (unsigned)g.can_id, g.can_dlc); }
	}
	check(all, "frames of 0..8 bytes, standard and extended, and a remote frame: all as sent");
	check(ours.stats().faults == 0 && bus.errorFrames == 0, "no faults, no error frames");
	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
