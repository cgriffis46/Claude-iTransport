// Host test for sx126x<TTransport> (and xsx126x), against simulated
// SX1262s (sim/SimSX126x.h) on the air the SX1276 simulation shares
// (sim/SimAir.h): on their own, with RFM95s, under the LoRaWAN MAC
// against the simulated TTN server, and as MeshCore nodes.
//
// g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -I../sx126x/inc -I../rfm95/inc -I../lorawan/inc -I../meshcore/inc -I../crypto/inc -I../third_party/monocypher -Isim -Istub -I../../isensor/inc -I../../iTransport/itransport/inc sx126x_test.cpp ../lorawan/src/*.cpp ../meshcore/src/*.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SPITransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp monocypher.o monocypher-ed25519.o -o sx126x_test
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "SimSX126x.h"
#include "SimSX1276.h"
#include "SimLoRaWanServer.h"
#include "xsx126x.h"   // pulls in sx126x.h
#include "rfm95.h"
#include "RegionUS915.h"
#include "LoRaWanMac.h"
#include "MeshNode.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using sim::Sx126x;
typedef sx126x<sim::Sx126xBus> Drv;

static lora::Config cfg915(uint8_t sf = 7) {
	lora::Config c = lora::defaultConfig(915000000u);
	c.sf = sf;
	return c;
}

// The RAK4631's radio: SX1262, TCXO on DIO3 (1.8 V, as MeshCore and
// Meshtastic configure it), RF switch on DIO2, DC-DC.
static sx126x_param_t rakParam() {
	sx126x_param_t p = sx126x_default_param(nullptr);
	p.tcxo = sx126::Tcxo::V1_8;
	p.tcxoStartMs = 5;
	p.dio2RfSwitch = true;
	return p;
}

// An SX1262 on the air, with its driver.
template <typename TDrv = Drv>
struct Node {
	Sx126x chip;
	sim::Sx126xPins pins;
	std::unique_ptr<TDrv> drv;
	uint32_t irqLatencyMs = 0;
	bool held = false;
	uint32_t holdUntil = 0;
	void irq() { if (irqLatencyMs) { held = true; holdUntil = chip.now + irqLatencyMs; } }
	explicit Node(sim::Air& air, sx126x_param_t p = rakParam()) : pins(chip) {
		air.add(chip);
		p.pins = &pins;
		drv.reset(new TDrv(p, chip));
		if (p.dio1Interrupt) chip.dio1 = [this]() { drv->onDio1(chip.now); irq(); };
	}
	bool ready() const { return drv->ready(); }
};

// An RFM95 on the same air.
struct Rfm {
	sim::Sx1276 chip;
	std::unique_ptr<rfm95<sim::Bus>> drv;
	bool held = false;
	uint32_t holdUntil = 0;
	explicit Rfm(sim::Air& air, uint8_t sync = 0x34) {
		air.add(chip);
		rfm95_param_t p = rfm95_default_param();
		p.syncWord = sync;
		drv.reset(new rfm95<sim::Bus>(p, chip));
	}
	bool ready() const { return drv->ready(); }
};

struct World {
	sim::Air air;
	uint32_t t = 0;
	std::vector<std::function<void(uint32_t)>> parts;
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++t) {
			air.tick(t);
			for (auto& p : parts) p(t);
		}
	}
	template <typename N> void add(N& n) {
		parts.push_back([&n](uint32_t now) { n.chip.tick(now);
			if (n.held && (int32_t)(now - n.holdUntil) < 0) return;
			n.held = false;
			for (int i = 0; i < 40; ++i) n.drv->main(now);
		});
	}
};

template <typename N> static bool startUp(World& w, N& n) {
	for (int i = 0; i < 300 && !n.ready(); ++i) w.run(1);
	return n.ready();
}

// The last packet a chip sent, or an empty one (so a check fails rather
// than the test crashing).
static sim::Radio::Sent lastSent(const sim::Radio& c) {
	return c.sent.empty() ? sim::Radio::Sent() : c.sent.back();
}

template <typename TDrv> static lora::Event next(TDrv& d, uint8_t* buf = nullptr, uint8_t cap = 0) {
	lora::Event e;
	e.kind = lora::ev_fault;
	e.len = 0xEE;   // "none"
	if (!d.takeEvent(&e, buf, cap)) { e.kind = lora::ev_fault; e.len = 0xEE; }
	return e;
}
static bool none(const lora::Event& e) { return e.kind == lora::ev_fault && e.len == 0xEE; }

// ---- SX126xCmds.h ----

static void testCmds() {
	using namespace sx126;
	// 915 MHz: 915e6 * 2^25 / 32e6 = 959447040 exactly (0x39300000).
	CHECK(pllSteps(915000000u) == 0x39300000u && freqFromPllSteps(0x39300000u) == 915000000u);
	// 910.525 MHz (MeshCore's US preset): 954754662.4 -> 954754662.
	CHECK(pllSteps(910525000u) == 954754662u);
	CHECK(freqFromPllSteps(pllSteps(902300000u)) == 902300000u);
	// The sync words LoRaMac-node writes as constants.
	CHECK(syncWordMsb(0x12) == 0x14 && syncWordLsb(0x12) == 0x24);
	CHECK(syncWordMsb(0x34) == 0x34 && syncWordLsb(0x34) == 0x44);
	// Bandwidths: LoRaMac-node's codes.
	CHECK(bandwidthCode(lora::Bw::Bw125k) == 0x04 && bandwidthCode(lora::Bw::Bw250k) == 0x05 && bandwidthCode(lora::Bw::Bw500k) == 0x06);
	CHECK(bandwidthCode(lora::Bw::Bw62_5k) == 0x03 && bandwidthCode(lora::Bw::Bw7_8k) == 0x00 && bandwidthCode(lora::Bw::Bw41_7k) == 0x0A);
	for (uint8_t i = 0; i < 10; ++i) CHECK(bwFromCode(bandwidthCode((lora::Bw)i)) == i);
	// Image calibration: LoRaMac-node's table, RadioLib's rule below 425 MHz.
	uint8_t b[2];
	imageCalibration(915000000u, b); CHECK(b[0] == 0xE1 && b[1] == 0xE9);
	imageCalibration(868100000u, b); CHECK(b[0] == 0xD7 && b[1] == 0xDB);
	imageCalibration(433175000u, b); CHECK(b[0] == 0x6B && b[1] == 0x6F);
	imageCalibration(490000000u, b); CHECK(b[0] == 0x75 && b[1] == 0x81);
	imageCalibration(315000000u, b); CHECK(b[0] == 77 && b[1] == 81);   // RadioLib: floor(310/4)=77, ceil(320/4)=80 -> 81
	// Symbol timeouts (SX126xSetLoRaSymbNumTimeout): 8 -> mant 4, exp 0;
	// 100 -> mant 13, exp 1 (104 symbols); 248 -> mant 31, exp 1.
	CHECK(symbTimeout(8).cmd == 8 && symbTimeout(8).reg == (4 << 3));
	CHECK(symbTimeout(100).cmd == 104 && symbTimeout(100).reg == (1 + (13 << 3)));
	CHECK(symbTimeout(248).cmd == 248 && symbTimeout(1000).cmd == 248);
	CHECK(symbTimeout(0).cmd == 0);
	// Packet status: -raw/2 dBm, SNR raw/4 rounded.
	CHECK(packetRssiDbm(102) == -51 && packetSnrDb(40) == 10 && packetSnrDb(0xF8) == -2);
	CHECK(chipMode(0x22) == kModeStbyRc && commandStatus(0x22) == 1);
}

// ---- startup ----

static void testStartup() {
	World w;
	Node<> a(w.air);
	w.add(a);
	CHECK(startUp(w, a));
	CHECK(a.chip.mode == Sx126x::StbyRc && a.chip.resets == 1 && a.chip.inReset == false);
	CHECK(a.chip.tcxoOn && a.chip.tcxoV == 2 && a.chip.tcxoDelay == 5 * 64);
	CHECK(a.chip.dio2 && a.chip.regulator == 1 && a.chip.packetType == 1 && a.chip.fallback == 0x20);
	CHECK(a.chip.calibrations == 1 && a.chip.devErrors == 0);
	CHECK(a.chip.syncWord() == 0x3444);
	CHECK(a.chip.regs[sx126::kRegTxClamp] == (0xC0 | 0x1E));   // read, OR'd, written back
	CHECK(a.chip.irqMask == Drv::kIrqMask && a.chip.dio1Mask == Drv::kDio1Mask);
	CHECK(a.chip.busyViolations == 0 && a.chip.badCommands == 0);
	CHECK(a.drv->stats().busyWaits >= 1);   // the calibration kept BUSY up for milliseconds
	CHECK(none(next(*a.drv)));

	// MeshCore's sync word: 0x12 is written as 0x1424.
	World w1;
	sx126x_param_t p = rakParam();
	p.syncWord = 0x12;
	Node<> m(w1.air, p);
	w1.add(m);
	CHECK(startUp(w1, m) && m.chip.syncWord() == 0x1424);

	// A crystal board (no TCXO): no SetDio3AsTcxoCtrl, still fine.
	World w2;
	sx126x_param_t px = rakParam();
	px.tcxo = sx126::Tcxo::None;
	Node<> x(w2.air, px);
	x.chip.hasTcxo = false;
	x.chip.por();
	w2.add(x);
	CHECK(startUp(w2, x) && !x.chip.tcxoOn);

	// The TCXO not configured: calibration fails for want of a clock
	// (XOSC_START_ERR): a fault, and again after the backoff.
	World w3;
	Node<> y(w3.air, px);   // the chip has its TCXO, the driver isn't told
	w3.add(y);
	w3.run(300);
	CHECK(!y.ready() && y.drv->stats().faults == 1 && next(*y.drv).kind == lora::ev_fault);
	w3.run(1100);
	CHECK(!y.ready() && y.drv->stats().faults == 2 && y.chip.resets == 2);

	// The wrong TCXO voltage (3.3 V, as Zephyr's RAK4631 devicetree has it,
	// on a module that needs 1.8 V in this simulation): the same.
	World w4;
	sx126x_param_t p33 = rakParam();
	p33.tcxo = sx126::Tcxo::V3_3;
	Node<> z(w4.air, p33);
	w4.add(z);
	w4.run(300);
	CHECK(!z.ready() && z.drv->stats().faults == 1);

	// Nothing there: the version string reads as zeros.
	World w5;
	Node<> n(w5.air);
	n.chip.present = false;
	w5.add(n);
	w5.run(300);
	CHECK(!n.ready() && n.drv->stats().faults == 1);
	// An SX1276 answering instead, or noise: not "SX126".
	World w6;
	Node<> o(w6.air);
	o.chip.versionString = "LLCC68 x";   // not an SX126x string
	o.chip.por();
	w6.add(o);
	w6.run(300);
	CHECK(!o.ready() && o.drv->stats().faults == 1);
	o.chip.versionString = "SX1268 V2D 2D02";   // an SX1268 is fine
	o.chip.por();
	w6.run(1100);
	CHECK(o.ready());

	// BUSY stuck high: a fault after kBusyTimeoutMs, not a hang.
	World w7;
	Node<> s(w7.air);
	s.chip.busyStuck = true;
	w7.add(s);
	w7.run(150);
	CHECK(!s.ready() && s.drv->stats().faults == 1);
	s.chip.busyStuck = false;
	w7.run(1200);
	CHECK(s.ready());

	// NRESET not wired: it starts all the same.
	World w8;
	Node<> r(w8.air);
	r.pins.wired = false;
	w8.add(r);
	CHECK(startUp(w8, r) && r.chip.resets == 0);
	CHECK(r.chip.busyViolations == 0);
}

// ---- links ----

static void testLink() {
	World w;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	std::vector<uint8_t> msg(200);
	for (size_t i = 0; i < msg.size(); ++i) msg[i] = (uint8_t)(i * 7 + 3);
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(b.drv->receivingContinuous() && b.chip.inRx() && b.chip.rxTimer == 0xFFFFFF);
	CHECK(a.drv->transmit(cfg915(), msg.data(), (uint8_t)msg.size()));
	CHECK(!a.drv->transmit(cfg915(), msg.data(), 10));   // one at a time
	w.run(400);
	uint8_t buf[255];
	lora::Event e = next(*a.drv);
	CHECK(e.kind == lora::ev_tx_done);
	const Sx126x::Sent s = lastSent(a.chip);
	CHECK(s.freqHz == 915000000u && s.sf == 7 && s.bw == (uint8_t)lora::Bw::Bw125k && s.crc && !s.invertIq && s.powerDbm == 14);
	CHECK(a.chip.paConfig[0] == 4 && a.chip.paConfig[1] == 7 && a.chip.paConfig[2] == 0 && a.chip.paConfig[3] == 1);
	CHECK(a.chip.regs[sx126::kRegOcp] == 0x38 && a.chip.ramp == 0x04);
	CHECK(a.chip.calImg[0] == 0xE1 && a.chip.calImg[1] == 0xE9);
	CHECK(a.chip.regs[sx126::kRegTxModulation] == 0x85);   // bit 2 kept set below 500 kHz
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 200 && std::memcmp(buf, msg.data(), 200) == 0);
	CHECK(e.rssiDbm == -51 && e.snrDb == 10);
	// Still listening: the next packet lands after the first in the
	// chip's buffer, and is read from where GetRxBufferStatus says.
	const uint8_t two[2] = {0xAB, 0xCD};
	CHECK(a.drv->transmit(cfg915(), two, 2));
	w.run(100);
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 2 && buf[0] == 0xAB && buf[1] == 0xCD && b.chip.rxStart == 200);
	// standby() ends it.
	CHECK(b.drv->standby());
	w.run(10);
	CHECK(b.drv->ready() && !b.chip.inRx() && b.chip.mode == Sx126x::StbyRc);
	CHECK(a.drv->transmit(cfg915(), two, 2));
	w.run(100);
	CHECK(none(next(*b.drv, buf, sizeof buf)));
	// Lengths: 1, 254 and 255 (one ReadBuffer, wrapping the 256 byte buffer).
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	for (int len : {1, 254, 255}) {
		std::vector<uint8_t> m((size_t)len);
		for (size_t i = 0; i < m.size(); ++i) m[i] = (uint8_t)(i * 13 + len);
		CHECK(a.drv->transmit(cfg915(), m.data(), (uint8_t)len));
		w.run(500);
		next(*a.drv);
		e = next(*b.drv, buf, sizeof buf);
		CHECK(e.kind == lora::ev_rx_done && e.len == len && std::memcmp(buf, m.data(), (size_t)len) == 0);
	}
	// 500 kHz: the TX modulation workaround clears bit 2 (and only it).
	CHECK(b.drv->standby());
	w.run(5);
	lora::Config wide = cfg915(8);
	wide.bw = lora::Bw::Bw500k;
	CHECK(b.drv->receive(wide, 0));
	w.run(10);
	std::vector<uint8_t> big(255, 0x5A);
	CHECK(a.drv->transmit(wide, big.data(), 255));
	w.run(300);
	CHECK(a.chip.regs[sx126::kRegTxModulation] == 0x81);
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 255 && std::memcmp(buf, big.data(), 255) == 0);
	CHECK(a.drv->transmit(cfg915(), two, 2));
	w.run(100);
	CHECK(a.chip.regs[sx126::kRegTxModulation] == 0x85);   // set back
	CHECK(a.chip.busyViolations == 0 && b.chip.busyViolations == 0 && a.chip.badCommands == 0 && b.chip.badCommands == 0);
	CHECK(a.drv->stats().faults == 0 && b.drv->stats().faults == 0);
}

// An SX1262 and an RFM95 (SX1276) talk: the same param.syncWord, the
// SX1276's 61 Hz frequency steps against the SX126x's 0.95 Hz ones.
static void testWithSx1276() {
	for (uint8_t sync : {0x12, 0x34}) {
		World w;
		sx126x_param_t p = rakParam();
		p.syncWord = sync;
		Node<> a(w.air, p);
		Rfm b(w.air, sync);
		w.add(a);
		w.add(b);
		CHECK(startUp(w, a) && startUp(w, b));
		lora::Config c = lora::defaultConfig(910525000u);
		c.bw = lora::Bw::Bw62_5k;
		c.preamble = 32;
		const uint8_t m1[12] = {'f', 'r', 'o', 'm', ' ', 'S', 'X', '1', '2', '6', '2', 0};
		uint8_t buf[64];
		CHECK(b.drv->receive(c, 0));
		w.run(10);
		CHECK(a.drv->transmit(c, m1, 12));
		w.run(300);
		lora::Event e = next(*b.drv, buf, sizeof buf);
		CHECK(e.kind == lora::ev_rx_done && e.len == 12 && std::memcmp(buf, m1, 12) == 0);
		CHECK(next(*a.drv).kind == lora::ev_tx_done);
		const uint8_t m2[3] = {1, 2, 3};
		CHECK(a.drv->receive(c, 0));
		w.run(10);
		CHECK(b.drv->transmit(c, m2, 3));
		w.run(300);
		e = next(*a.drv, buf, sizeof buf);
		CHECK(e.kind == lora::ev_rx_done && e.len == 3 && buf[2] == 3);
	}
	// SF11 at 125 kHz: low data rate optimisation on both, or nothing.
	{
		World w;
		Node<> a(w.air);
		Rfm b(w.air);
		w.add(a);
		w.add(b);
		CHECK(startUp(w, a) && startUp(w, b));
		const uint8_t m[8] = {8, 7, 6, 5, 4, 3, 2, 1};
		uint8_t buf[16];
		CHECK(b.drv->receive(cfg915(11), 0));
		w.run(10);
		CHECK(a.drv->transmit(cfg915(11), m, 8));
		w.run(1500);
		CHECK(a.chip.modLdro == 1 && lastSent(a.chip).ldro);
		lora::Event e = next(*b.drv, buf, sizeof buf);
		CHECK(e.kind == lora::ev_rx_done && e.len == 8 && buf[7] == 1);
	}
	// Different sync words: nothing.
	World w;
	sx126x_param_t p = rakParam();
	p.syncWord = 0x12;
	Node<> a(w.air, p);
	Rfm b(w.air, 0x34);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	const uint8_t m[3] = {1, 2, 3};
	CHECK(a.drv->transmit(cfg915(), m, 3));
	w.run(200);
	uint8_t buf[8];
	CHECK(none(next(*b.drv, buf, sizeof buf)));
}

// LoRaWAN's downlinks: I/Q inverted. The receiver also needs the IQ
// polarity workaround (0x0736 bit 2 cleared), read-modified-written.
static void testIqInversion() {
	World w;
	Rfm gw(w.air);
	Node<> dev(w.air);
	w.add(gw);
	w.add(dev);
	CHECK(startUp(w, gw) && startUp(w, dev));
	lora::Config down = cfg915();
	down.invertIq = true;
	down.crc = false;
	const uint8_t msg[5] = {9, 8, 7, 6, 5};
	uint8_t buf[16];
	CHECK(dev.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(dev.chip.regs[sx126::kRegIqPolarity] == 0x0D);
	CHECK(gw.drv->transmit(down, msg, 5));
	w.run(100);
	CHECK(none(next(*dev.drv, buf, sizeof buf)));
	CHECK(dev.drv->standby());
	w.run(5);
	CHECK(dev.drv->receive(down, 0));
	w.run(10);
	CHECK(dev.chip.regs[sx126::kRegIqPolarity] == 0x09 && dev.chip.pktIq == 1 && dev.chip.pktCrc == 0);
	CHECK(gw.drv->transmit(down, msg, 5));
	w.run(100);
	lora::Event e = next(*dev.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 5 && buf[4] == 5);
	// And the other way: an SX1262 sending inverted, an RFM95 receiving.
	CHECK(next(*gw.drv).kind == lora::ev_tx_done && next(*gw.drv).kind == lora::ev_tx_done);
	CHECK(gw.drv->receive(down, 0));
	w.run(10);
	CHECK(dev.drv->transmit(down, msg, 5));
	w.run(100);
	e = next(*gw.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 5);
	// Back to normal: the bit set again.
	CHECK(dev.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(dev.chip.regs[sx126::kRegIqPolarity] == 0x0D);
}

static void testRxSingle() {
	World w;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	uint8_t buf[255];
	// Nothing sent: Timeout after 8 symbols (8.2 ms, plus the TCXO's 5).
	uint32_t t0 = w.t;
	CHECK(b.drv->receive(cfg915(), 8));
	lora::Event e;
	while (none(e = next(*b.drv, buf, sizeof buf)) && w.t - t0 < 300) w.run(1);
	CHECK(e.kind == lora::ev_rx_timeout && w.t - t0 < 25);
	CHECK(b.drv->ready() && b.chip.symbNum == 8 && b.chip.regs[sx126::kRegSyncTimeout] == (4 << 3));
	CHECK(b.chip.rxTimer == sx126::kRxSingleTimer && b.chip.regs[sx126::kRegRxGain] == 0x94);
	// Over 248 symbols: cut to 248 (254 ms at SF7).
	t0 = w.t;
	CHECK(b.drv->receive(cfg915(), 300));
	while (none(e = next(*b.drv, buf, sizeof buf)) && w.t - t0 < 600) w.run(1);
	CHECK(e.kind == lora::ev_rx_timeout && b.chip.symbNum == 248 && w.t - t0 >= 254 && w.t - t0 < 275);
	CHECK(!b.drv->receive(cfg915(), 1024));   // iLoRaRadio's own limit
	// A packet begun within the window is received whole.
	const uint8_t msg[20] = {5};
	CHECK(b.drv->receive(cfg915(), 30));
	w.run(8);
	CHECK(a.drv->transmit(cfg915(), msg, 20));
	w.run(150);
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 20 && b.drv->ready() && b.chip.rxStart == 0);
	// A long packet far beyond the window: no "stuck" fault.
	std::vector<uint8_t> longMsg(200, 0x3C);
	CHECK(b.drv->receive(cfg915(10), 8));
	w.run(6);
	CHECK(a.drv->transmit(cfg915(10), longMsg.data(), 200));
	w.run(2000);
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 200 && b.drv->stats().faults == 0 && b.drv->ready());
	// A bad payload CRC: reported, not delivered.
	b.chip.corruptNext = 1;
	CHECK(b.drv->receive(cfg915(), 30));
	w.run(8);
	CHECK(a.drv->transmit(cfg915(), msg, 20));
	w.run(150);
	CHECK(next(*b.drv, buf, sizeof buf).kind == lora::ev_crc_error && none(next(*b.drv, buf, sizeof buf)));
	CHECK(b.drv->stats().crcErrors == 1 && b.drv->ready());
	// A bad header: in an RX single, a CRC error too.
	b.chip.headerErrorNext = 1;
	CHECK(b.drv->receive(cfg915(), 30));
	w.run(8);
	CHECK(a.drv->transmit(cfg915(), msg, 20));
	w.run(150);
	CHECK(next(*b.drv, buf, sizeof buf).kind == lora::ev_crc_error && b.drv->stats().headerErrors == 1 && b.drv->ready());
	// Listening, a bad header is counted and listening goes on.
	b.chip.headerErrorNext = 1;
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(a.drv->transmit(cfg915(), msg, 20));
	w.run(150);
	CHECK(none(next(*b.drv, buf, sizeof buf)) && b.drv->receivingContinuous() && b.drv->stats().headerErrors == 2);
	CHECK(a.drv->transmit(cfg915(), msg, 20));
	w.run(150);
	CHECK(next(*b.drv, buf, sizeof buf).kind == lora::ev_rx_done);
	// RX boosted gain.
	World w2;
	sx126x_param_t pb = rakParam();
	pb.rxBoosted = true;
	Node<> c(w2.air, pb);
	w2.add(c);
	CHECK(startUp(w2, c) && c.drv->receive(cfg915(), 0));
	w2.run(10);
	CHECK(c.chip.regs[sx126::kRegRxGain] == 0x96);
	CHECK(a.chip.busyViolations == 0 && b.chip.busyViolations == 0);
}

static void testChannelBusy() {
	World w;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	CHECK(!b.drv->busy() && !b.drv->channelBusy());
	CHECK(b.drv->receive(cfg915(), 0));
	CHECK(b.drv->busy());
	w.run(10);
	CHECK(!b.drv->busy() && b.drv->receivingContinuous() && !b.drv->channelBusy());
	std::vector<uint8_t> msg(100, 0x42);
	CHECK(a.drv->transmit(cfg915(), msg.data(), 100));
	const uint32_t t0 = w.t;
	while (!b.drv->channelBusy() && w.t - t0 < 100) w.run(1);
	CHECK(b.drv->channelBusy() && a.chip.txOn);
	uint8_t buf[128];
	lora::Event e;
	while (none(e = next(*b.drv, buf, sizeof buf)) && w.t - t0 < 500) w.run(1);
	CHECK(e.kind == lora::ev_rx_done && !b.drv->channelBusy());
	// A header and no packet: forgotten after a 255 byte packet's time.
	b.chip.raise(sx126::kIrqHeaderValid);
	w.run(5);
	CHECK(b.drv->channelBusy());
	const uint32_t limit = lora::timeOnAirUs(cfg915(), 255) / 1000u + Drv::kRxMarginMs;
	w.run(limit - 20);
	CHECK(b.drv->channelBusy());
	w.run(40);
	CHECK(!b.drv->channelBusy() && b.drv->receivingContinuous());
}

struct SimClock : iClock {
	uint32_t* ms;
	explicit SimClock(uint32_t* m) : ms(m) {}
	uint32_t ticksPerSecond() const override { return 32768; }
	uint32_t now() override { return (uint32_t)((uint64_t)*ms * 32768 / 1000); }
};

// DIO1 stamps TxDone, RxDone and Timeout the moment they happen.
static void testDio1AndClock() {
	World w;
	sx126x_param_t p = rakParam();
	p.dio1Interrupt = true;
	p.pollMs = 50;
	Node<> a(w.air, p), b(w.air, p);
	a.irqLatencyMs = 4;
	b.irqLatencyMs = 3;
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	SimClock clk(&w.t);
	a.drv->setClock(&clk);
	CHECK(a.drv->ticksPerSecond() == 32768 && a.drv->maxPowerDbm() == 22);
	const uint8_t msg[10] = {0};
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(a.drv->transmit(cfg915(), msg, 10));
	w.run(120);
	uint8_t buf[16];
	lora::Event e = next(*a.drv);
	CHECK(e.kind == lora::ev_tx_done);
	const uint32_t end = lastSent(a.chip).end;
	CHECK(e.ticks == (uint32_t)((uint64_t)end * 32768 / 1000));
	e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.ticks == end);
	CHECK(b.drv->standby());
	w.run(5);
	const uint32_t t0 = w.t;
	CHECK(b.drv->receive(cfg915(), 5));
	while (none(e = next(*b.drv, buf, sizeof buf)) && w.t - t0 < 300) w.run(1);
	CHECK(e.kind == lora::ev_rx_timeout && w.t - t0 < 25);   // well before the 50 ms poll
}

// Power: held between -9 and the board's maximum (22); OCP from the
// current limit, written after SetPaConfig (which resets it).
static void testPower() {
	World w;
	sx126x_param_t p = rakParam();
	p.maxPowerDbm = 30;   // cut to 22
	p.currentLimitMa = 100;
	Node<> a(w.air, p);
	w.add(a);
	CHECK(startUp(w, a) && a.drv->maxPowerDbm() == 22);
	const uint8_t m[1] = {1};
	for (int want : {30, 22, 0, -9, -20}) {
		lora::Config c = cfg915();
		c.powerDbm = (int8_t)want;
		CHECK(a.drv->transmit(c, m, 1));
		w.run(60);
		next(*a.drv);
		const int got = want > 22 ? 22 : want < -9 ? -9 : want;
		CHECK(lastSent(a.chip).powerDbm == got);
		CHECK(a.chip.regs[sx126::kRegOcp] == 40);   // 100 mA / 2.5
	}
	World w2;
	sx126x_param_t p2 = rakParam();
	p2.maxPowerDbm = 14;
	Node<> b(w2.air, p2);
	w2.add(b);
	CHECK(startUp(w2, b) && b.drv->maxPowerDbm() == 14);
	lora::Config c = cfg915();
	c.powerDbm = 20;
	CHECK(b.drv->transmit(c, m, 1));
	w2.run(60);
	CHECK(lastSent(b.chip).powerDbm == 14);
}

// Image calibration only when the band changes.
static void testImageCalibration() {
	World w;
	Node<> a(w.air);
	w.add(a);
	CHECK(startUp(w, a));
	auto count = [&]() { int n = 0; for (uint8_t o : a.chip.opcodes) n += o == sx126::kCmdCalibrateImage; return n; };
	const uint8_t m[1] = {1};
	CHECK(a.drv->transmit(cfg915(), m, 1));
	w.run(60);
	lora::Config c = cfg915();
	c.freqHz = 903900000u;   // same band
	CHECK(a.drv->transmit(c, m, 1));
	w.run(60);
	CHECK(count() == 1);
	c.freqHz = 868100000u;
	CHECK(a.drv->transmit(c, m, 1));
	w.run(60);
	CHECK(count() == 2 && a.chip.calImg[0] == 0xD7 && a.chip.calImg[1] == 0xDB);
	CHECK(lastSent(a.chip).freqHz == 868100000u);
}

// powerDown(): a cold sleep, BUSY high; the next request wakes the chip
// (that transfer is lost), runs the startup again, then the request.
static void testSleep() {
	World w;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	CHECK(a.drv->powerDown());
	w.run(5);
	CHECK(a.chip.mode == Sx126x::Sleep && a.drv->asleep() && a.drv->ready());
	CHECK(a.drv->powerDown());   // asleep already: nothing to do
	w.run(50);
	CHECK(a.chip.mode == Sx126x::Sleep && a.chip.wakes == 0);
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	const uint8_t m[4] = {4, 3, 2, 1};
	CHECK(a.drv->transmit(cfg915(), m, 4));
	w.run(100);
	CHECK(a.chip.wakes == 1 && !a.drv->asleep() && a.chip.calibrations == 2 && a.chip.tcxoOn);   // the startup's again
	CHECK(next(*a.drv).kind == lora::ev_tx_done);
	uint8_t buf[8];
	lora::Event e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 4 && buf[0] == 4);
	CHECK(a.chip.busyViolations == 0 && a.drv->stats().faults == 0);
}

// A transmission that never ends; a bus that stops; a transfer error.
static void testFaults() {
	World w;
	Node<> a(w.air);
	w.add(a);
	CHECK(startUp(w, a));
	a.chip.txBroken = true;
	const uint8_t msg[10] = {0};
	CHECK(a.drv->transmit(cfg915(), msg, 10));
	w.run(300);
	CHECK(next(*a.drv).kind == lora::ev_fault && a.drv->stats().faults == 1 && !a.drv->ready());
	a.chip.txBroken = false;
	w.run(1200);
	CHECK(a.drv->ready() && a.chip.resets == 2);   // started again from NRESET
	CHECK(a.drv->transmit(cfg915(), msg, 10));
	w.run(100);
	CHECK(next(*a.drv).kind == lora::ev_tx_done);

	World w2;
	Node<> b(w2.air);
	w2.add(b);
	CHECK(startUp(w2, b));
	b.chip.stuck = true;
	CHECK(b.drv->transmit(cfg915(), msg, 10));
	w2.run(300);
	CHECK(b.drv->stats().faults >= 1);
	b.chip.stuck = false;
	w2.run(1300);
	CHECK(b.drv->ready());

	World w3;
	Node<> c(w3.air);
	w3.add(c);
	CHECK(startUp(w3, c));
	c.drv->main(w3.t);   // (no-op: idle)
	struct Peek : Drv { using Drv::Drv; sim::Sx126xBus& bus() { return *this; } };
	(void)sizeof(Peek);
	c.chip.refuse = true;   // the transport can't start transfers
	CHECK(c.drv->transmit(cfg915(), msg, 10));
	w3.run(300);
	CHECK(c.drv->stats().faults >= 1);
	c.chip.refuse = false;
	w3.run(1300);
	CHECK(c.drv->ready());
}

// More packets than event slots, none taken: the extra one is counted.
static void testEventOverflow() {
	World w;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	const uint8_t msg[3] = {1, 2, 3};
	for (int i = 0; i < 3; ++i) {
		CHECK(a.drv->transmit(cfg915(), msg, 3));
		w.run(60);
		next(*a.drv);
	}
	CHECK(b.drv->stats().rxDone == 3 && b.drv->stats().eventsDropped == 1);
}

// itransport's real SpiBlockTransport underneath: header and data as two
// HAL calls under one chip-select.
static void testRealSpi() {
	World w;
	Node<sx126x<sim::Sx126xSpi>> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	CHECK(a.chip.syncWord() == 0x3444 && a.chip.tcxoOn);
	std::vector<uint8_t> msg(255);
	for (size_t i = 0; i < msg.size(); ++i) msg[i] = (uint8_t)(255 - i);
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(a.drv->transmit(cfg915(), msg.data(), 255));
	w.run(600);
	uint8_t buf[255];
	lora::Event e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 255 && std::memcmp(buf, msg.data(), 255) == 0);
	CHECK(a.chip.busyViolations == 0 && b.chip.busyViolations == 0 && a.chip.badCommands == 0);
}

static void testTickRollover() {
	World w;
	w.t = 0xFFFFFF00u;
	Node<> a(w.air), b(w.air);
	w.add(a);
	w.add(b);
	CHECK(startUp(w, a) && startUp(w, b));
	const uint8_t msg[30] = {7};
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(a.drv->transmit(cfg915(), msg, 30));
	w.run(300);
	uint8_t buf[64];
	CHECK(next(*a.drv).kind == lora::ev_tx_done);
	lora::Event e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 30);
	CHECK(a.drv->stats().faults == 0 && b.drv->stats().faults == 0);
}

// xsx126x: the thread sleeps (ms turned into kernel ticks), DIO1 wakes it.
static void testRtosVariant() {
	for (uint32_t hz : {1000u, 32768u}) {
		g_rtos = SimRtos();
		g_rtos.tickFreq = hz;
		int token = 0;
		g_rtos.current = &token;
		World w;
		sx126x_param_t p = rakParam();
		p.dio1Interrupt = true;
		p.pollMs = 20;
		Node<xsx126x<sim::Sx126xBus>> a(w.air, p);
		w.add(a);
		CHECK(startUp(w, a));
		const uint8_t msg[10] = {0};
		CHECK(a.drv->transmit(cfg915(), msg, 10));
		w.run(100);
		CHECK(next(*a.drv).kind == lora::ev_tx_done);
		CHECK(g_rtos.sets > 0 && g_rtos.blocks > 0);
		// The idle sleep, 100 ms, in ticks.
		CHECK(g_rtos.lastTimeout == (hz == 1000u ? 100u : 3277u));
		a.drv->wakeFromIsr();
		CHECK(g_rtos.flags[&token] != 0);
	}
	g_rtos = SimRtos();
}

// ---- LoRaWAN over the SX1262, against the simulated TTN server ----

namespace lw {
using namespace lorawan;
static const uint8_t kDevEui[8] = {0x70, 0xB3, 0xD5, 0x7E, 0xD0, 0x05, 0x12, 0x34};
static const uint8_t kJoinEui[8] = {0, 0, 0, 0, 0, 0, 0, 0};
static const uint8_t kAppKey[16] = {0x2B, 0x7E, 0x15, 0x16, 0x28, 0xAE, 0xD2, 0xA6, 0xAB, 0xF7, 0x15, 0x88, 0x09, 0xCF, 0x4F, 0x3C};
struct MemStore : iSessionStore {
	std::vector<uint8_t> data;
	bool load(uint8_t* p, uint16_t len) override {
		if (data.size() != len) return false;
		std::memcpy(p, data.data(), len);
		return true;
	}
	bool save(const uint8_t* p, uint16_t len) override { data.assign(p, p + len); return true; }
};
}

static void testLoRaWan() {
	using namespace lorawan;
	sim::Air air;
	sim::LoRaWanServer ns;
	std::memcpy(ns.devEui, lw::kDevEui, 8);
	std::memcpy(ns.joinEui, lw::kJoinEui, 8);
	std::memcpy(ns.appKey, lw::kAppKey, 16);
	ns.attach(air);
	Sx126x chip;
	sim::Sx126xPins pins(chip);
	air.add(chip);
	sx126x_param_t rp = rakParam();
	rp.pins = &pins;
	rp.dio1Interrupt = true;
	Drv radio(rp, chip);
	chip.dio1 = [&]() { radio.onDio1(chip.now); };
	RegionUS915 region{2};
	lw::MemStore store;
	MacParam mp = defaultMacParam();
	std::memcpy(mp.devEui, lw::kDevEui, 8);
	std::memcpy(mp.joinEui, lw::kJoinEui, 8);
	std::memcpy(mp.appKey, lw::kAppKey, 16);
	mp.radioWakeMs = 3 + rp.tcxoStartMs;   // the TCXO starts before each RX
	Mac mac(radio, region, store, mp);
	std::vector<MacEvent> events;
	std::vector<std::vector<uint8_t>> downs;
	uint32_t t = 1000;
	auto run = [&](uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++t) {
			air.tick(t);
			ns.tick(t);
			chip.tick(t);
			for (int k = 0; k < 40; ++k) mac.main(t);
			MacEvent e;
			uint8_t buf[242];
			while (mac.takeEvent(&e, buf, sizeof buf)) {
				events.push_back(e);
				if (e.kind == mac_ev_downlink) downs.push_back(std::vector<uint8_t>(buf, buf + e.len));
			}
		}
	};
	auto count = [&](MacEventKind k) { int n = 0; for (auto& e : events) n += e.kind == k; return n; };
	auto until = [&](std::function<bool()> done, uint32_t maxMs) {
		for (uint32_t i = 0; i < maxMs && !done(); ++i) run(1);
		return done();
	};
	mac.begin(t);
	CHECK(mac.join());
	CHECK(until([&] { return count(mac_ev_joined) > 0; }, 60000));
	CHECK(mac.joined() && mac.devAddr() == ns.devAddr && ns.joinRequests >= 1);
	// An uplink, answered with a downlink on port 5 in RX1.
	sim::LoRaWanServer::Plan plan;
	plan.port = 5;
	plan.payload = {'h', 'i'};
	ns.plans.push_back(plan);
	const std::string up = "sx1262";
	CHECK(mac.send(2, (const uint8_t*)up.data(), (uint8_t)up.size(), false));
	CHECK(until([&] { return count(mac_ev_tx_done) > 0; }, 60000));
	CHECK(!ns.ups.empty() && std::string(ns.ups.back().payload.begin(), ns.ups.back().payload.end()) == up);
	CHECK(downs.size() == 1 && downs[0] == std::vector<uint8_t>({'h', 'i'}));
	CHECK(count(mac_ev_fault) == 0 && radio.stats().faults == 0 && chip.busyViolations == 0);
	CHECK(chip.syncWord() == 0x3444);
}

// ---- MeshCore: an SX1262 node and an RFM95 node on one channel ----

static void testMeshCore() {
	using namespace meshcore;
	World w;
	sx126x_param_t p = rakParam();
	p.syncWord = 0x12;   // MeshCore's
	p.dio1Interrupt = true;
	::Node<> rak(w.air, p);
	Rfm rfm(w.air, 0x12);
	LocalIdentity idA, idB;
	uint8_t seed[32];
	for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(i * 3 + 1);
	while (!idA.fromSeed(seed)) ++seed[0];
	for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(i * 5 + 2);
	while (!idB.fromSeed(seed)) ++seed[0];
	NodeParam np = defaultNodeParam();
	np.randomSeed = 7;
	meshcore::Node a(*rak.drv, idA, np);
	np.randomSeed = 8;
	meshcore::Node b(*rfm.drv, idB, np);
	a.addChannel(kPublicChannelKey, 16);
	b.addChannel(kPublicChannelKey, 16);
	std::vector<std::string> gotA, gotB;
	int advertsB = 0;
	w.parts.push_back([&](uint32_t now) {
		rak.chip.tick(now);
		rfm.chip.tick(now);
		for (int i = 0; i < 40; ++i) { a.main(now); b.main(now); }
		NodeEvent e;
		uint8_t buf[200];
		while (a.takeEvent(&e, buf, sizeof buf)) if (e.kind == node_ev_group_text) gotA.push_back((const char*)buf);
		while (b.takeEvent(&e, buf, sizeof buf)) {
			if (e.kind == node_ev_group_text) gotB.push_back((const char*)buf);
			if (e.kind == node_ev_advert) ++advertsB;
		}
	});
	w.run(300);
	a.begin(w.t);
	b.begin(w.t);
	w.run(50);
	CHECK(rak.chip.inRx() && rak.chip.freqHz() > 910524000u && rak.chip.freqHz() < 910526000u);
	CHECK(a.sendGroupText(0, 1700000000u, "rak", "hello from the RAK4631"));
	for (int i = 0; i < 3000 && gotB.empty(); ++i) w.run(1);
	CHECK(gotB.size() == 1 && gotB[0] == "rak: hello from the RAK4631");
	CHECK(b.sendGroupText(0, 1700000001u, "rfm", "and back"));
	for (int i = 0; i < 3000 && gotA.empty(); ++i) w.run(1);
	CHECK(gotA.size() == 1 && gotA[0] == "rfm: and back");
	AdvertData ad = AdvertData();
	ad.type = 1;
	std::strcpy(ad.name, "RAK4631");
	CHECK(a.sendAdvert(1700000002u, ad, true));
	for (int i = 0; i < 3000 && advertsB == 0; ++i) w.run(1);
	CHECK(advertsB == 1);
	CHECK(rak.chip.busyViolations == 0 && rak.drv->stats().faults == 0);
}

int main() {
	testCmds();
	testStartup();
	testLink();
	testWithSx1276();
	testIqInversion();
	testRxSingle();
	testChannelBusy();
	testDio1AndClock();
	testPower();
	testImageCalibration();
	testSleep();
	testFaults();
	testEventOverflow();
	testRealSpi();
	testTickRollover();
	testRtosVariant();
	testLoRaWan();
	testMeshCore();
	std::printf("sx126x_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
