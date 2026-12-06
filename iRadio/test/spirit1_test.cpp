// Host test for spirit1<TTransport>, against a simulated SPIRIT1
// (sim/SimSpirit1.h): startup (SDN or SRES), the registers it writes,
// packets on hopping frequencies each with its VCO calibration, the
// interrupt and polled paths, and faults (no chip, no lock, no TX end,
// stuck in TX, refused, stuck and failing transfers, a short FIFO), over
// a bare transport and the real SpiBlockTransport; tick rollover.
//
// g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -I../spirit1/inc -Isim -I../../isensor/inc -I../../iTransport/itransport/inc spirit1_test.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o spirit1_test
#include <cmath>
#include <cstdio>
#include <cstring>
#include "SimSpirit1.h"
#include "spirit1.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace spirit;

static spirit1_param_t davisParam(spirit::iPins* pins) {
	spirit1_param_t p = spirit1_default_param(pins);
	p.baseHz = 902355835;
	p.bitRate = 19200;
	p.fdevHz = 9900;
	p.chFltHz = 100000;
	p.mod = Mod::Fsk;
	p.powerDbm = 11.6f;
	p.preambleBytes = 1;
	p.syncBytes = 1;
	p.syncWord = 0xFF000000;
	p.payloadLen = 18;
	return p;
}

// Runs the driver and the chip for ms, a ms at a time, many passes a ms
// (the bare transport finishes a transfer in a couple of polls).
template <typename D>
struct Rig {
	sim::Spirit1& chip;
	D& d;
	uint32_t now;
	Rig(sim::Spirit1& c, D& drv, uint32_t start = 1000) : chip(c), d(drv), now(start) {}
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			for (int k = 0; k < 400; ++k) d.main(now);
			chip.step(1000);
			++now;
		}
	}
	bool runUntil(bool (*pred)(D&), uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			if (pred(d)) return true;
			run(1);
		}
		return pred(d);
	}
};

template <typename D> static bool isReady(D& d) { return d.ready(); }
template <typename D> static bool isArmed(D& d) { return d.armed(); }
template <typename D> static bool isFailed(D& d) { return d.failed(); }

static const sim::Spirit1::Packet& last(const sim::Spirit1& c) {
	static sim::Spirit1::Packet none = {};
	return c.sent.empty() ? none : c.sent.back();
}

static void frame(uint8_t* b, uint8_t seed) { for (int i = 0; i < 18; ++i) b[i] = (uint8_t)(seed * 31 + i * 7); }

static void testStartup() {
	sim::Spirit1 chip;
	sim::Spirit1Pins pins(chip);
	spirit1<sim::Spirit1Bus> d(davisParam(&pins), chip);
	Rig<spirit1<sim::Spirit1Bus>> r(chip, d);
	CHECK(r.runUntil(isReady, 50));
	CHECK(pins.toggles == 2);
	CHECK(chip.badCmds == 0);
	CHECK(d.stats().partNumber == 0x01 && d.stats().version == 0x30);
	// ST's values for a 50 MHz crystal
	CHECK(chip.reg(kIfOffsetAna) == 54);
	CHECK(chip.reg(kChSpace + 1) == ifOffsetDig(50000000));
	CHECK((chip.reg(kXoRcoTest) & 0x08) == 0);          // digital divider on
	CHECK((chip.reg(kAnaFuncConf0) & 0x40) != 0);
	CHECK(chip.reg(kSynthConfig0) == 0xA0);
	CHECK((chip.reg(kDemConfig) & 0x02) == 0);
	CHECK(chip.reg(kIqc) == 0x80 && chip.reg(kIqc + 1) == 0xE3 && chip.reg(kReg0xBC) == 0x22);
	CHECK((chip.reg(kAfc2) & 0x80) != 0);
	CHECK((chip.reg(kFdev0) & 0x08) == (sim::Spirit1::resetValue(kFdev0) & 0x08));
	CHECK(chip.reg(kGpio3Conf) == 0x02);
	CHECK(chip.reg(0x93) == (kIrq0TxDataSent | kIrq0TxFifoError));
	CHECK(chip.reg(kPcktCtrl4) == 0x00 && chip.reg(kPcktCtrl4 + 1) == 0x00 && chip.reg(kPcktCtrl4 + 2) == 0x00 && chip.reg(kPcktCtrl4 + 3) == 0x00);
	CHECK(chip.reg(kSync4 + 3) == 0xFF && chip.reg(kSync4) == 0 && chip.reg(kSync4 + 1) == 0 && chip.reg(kSync4 + 2) == 0);
	CHECK(chip.reg(kPcktLen1) == 0 && chip.reg(kPcktLen1 + 1) == 18);
	CHECK((chip.reg(kPaPower0) & 0x07) == 7);
	CHECK(chip.reg(kPaPower8) == paDbmToReg(902355835, 11.6f));
	CHECK(paDbmToReg(915000000, 11.6f) == 1 && paDbmToReg(915000000, 0.0f) == 25 && paDbmToReg(915000000, -20.0f) == 71);   // ST's 915 curve: -2.11 x + 25.66, -2.00 x + 31.28 below
	CHECK((chip.reg(kSynthConfig1) & 0x80) == (chip.synthConfig1 & 0x80));   // reference divider restored
	CHECK(std::abs((int32_t)chip.freqHz() - 902355835) < 100);
	CHECK(chip.vcoCals == 2);   // TX and RX
	CHECK((chip.reg(kRcoVcoCalibrIn1) & 0x7F) == sim::Spirit1::vcoWord(chip.freqHz(), true));
	CHECK((chip.reg(kRcoVcoCalibrIn0) & 0x7F) == sim::Spirit1::vcoWord(chip.freqHz(), false));
	CHECK((chip.reg(kRcoVcoCalibrIn1) & 0x80) == (sim::Spirit1::resetValue(kRcoVcoCalibrIn1) & 0x80));
	CHECK((chip.reg(kProtocol2) & kProtocol2VcoCal) == 0);
	// the data rate, deviation as set
	uint8_t m, e;
	datarateME(19200, 50000000, true, &m, &e);
	CHECK(chip.reg(kMod1) == m && (chip.reg(kMod0) & 0x0F) == e);
	CHECK(std::abs((int32_t)datarateBps(m, e, 50000000, true) - 19200) < 20);
	fdevME(9900, 50000000, &m, &e);
	CHECK(fdevHz(m, e, 50000000) == 9918);
	CHECK(chip.state() == kStateReady);
}

template <typename D>
static bool sendOne(Rig<D>& r, uint32_t hz, uint8_t seed) {
	uint8_t b[18];
	frame(b, seed);
	if (!r.d.load(hz, b, 18)) return false;
	if (!r.runUntil(isArmed<D>, 20)) return false;
	if (!r.d.fire()) return false;
	r.run(20);   // 144 bits at 19.2 kb/s: 7.5 ms
	uint32_t ms;
	return r.d.takeSent(&ms);
}

static void testSend() {
	typedef spirit1<sim::Spirit1Bus> D;
	sim::Spirit1 chip;
	sim::Spirit1Pins pins(chip);
	D d(davisParam(&pins), chip);
	Rig<D> r(chip, d);
	CHECK(r.runUntil(isReady<D>, 50));
	uint8_t b[18];
	frame(b, 1);
	CHECK(!d.load(902355835, b, 17));        // wrong length
	CHECK(!d.load(433000000, b, 18));        // not the high band
	CHECK(!d.fire());                        // nothing loaded
	CHECK(d.load(902355835, b, 18));
	CHECK(!d.load(902355835, b, 18));        // one at a time
	CHECK(r.runUntil(isArmed<D>, 20));
	CHECK(chip.fifoCount() == 18);
	CHECK(chip.vcoCals == 2);                // same frequency: no calibration
	CHECK(d.fire());
	CHECK(!d.fire());
	r.run(1);
	CHECK(chip.sent.size() == 1);
	r.run(20);
	uint32_t ms = 0;
	CHECK(d.takeSent(&ms));
	CHECK(!d.takeSent(&ms));
	CHECK(d.ready());
	CHECK(chip.sent.size() == 1);
	if (chip.sent.empty()) return;
	const sim::Spirit1::Packet& p = chip.sent[0];
	CHECK(p.data.size() == 18 && memcmp(p.data.data(), b, 18) == 0);
	CHECK(std::abs((int32_t)p.freqHz - 902355835) < 100);
	CHECK(std::abs((int32_t)p.bitRate - 19200) < 20);
	CHECK(p.fdevHz == 9918);
	CHECK(p.mod == 0x00);
	CHECK(p.preambleBytes == 1 && p.syncBytes == 1 && p.sync[3] == 0xFF);
	CHECK(p.vcoOk);
	CHECK(p.airUs > 8000 && p.airUs < 8500);   // 20 bytes at 19.2 kb/s
	CHECK(chip.reg(kVcoBuffer) == 0x11 && chip.reg(kPmConfig1) == 0x20 && (chip.reg(kPaPower0) & 0xC0) == 0);
	CHECK(chip.badCmds == 0);

	// hop through the US table: each packet on its own frequency, calibrated
	for (int i = 0; i < 51; ++i) {
		const uint32_t hz = 902000000u + (uint32_t)((i * 37) % 51) * 520000u + 355835u;
		CHECK(sendOne(r, hz, (uint8_t)i));
		CHECK(std::abs((int32_t)last(chip).freqHz - (int32_t)hz) < 200);   // two quantizations (ST's calibration)
		CHECK(last(chip).vcoOk);
		CHECK(d.actualHz(hz) == last(chip).freqHz);
	}
	CHECK(chip.sent.size() == 52);
	CHECK(d.stats().sent == 52);
	CHECK(d.stats().faults == 0);
	CHECK(chip.badCmds == 0);
	// across the VCO_L/VCO_H boundary and the PA curves' 900 MHz
	CHECK(sendOne(r, 860000000, 3) && last(chip).vcoOk && (chip.reg(kSynthConfig1) & 0x06) == 0x04);
	CHECK(sendOne(r, 868300000, 4) && last(chip).vcoOk && (chip.reg(kSynthConfig1) & 0x06) == 0x02);
}

static void testIrqPin() {
	typedef spirit1<sim::Spirit1Bus> D;
	sim::Spirit1 chip;
	sim::Spirit1Pins pins(chip);
	spirit1_param_t p = davisParam(&pins);
	p.irqPin = true;
	p.pollMs = 50;   // the backstop: only the interrupt is quick
	D d(p, chip);
	Rig<D> r(chip, d);
	CHECK(r.runUntil(isReady<D>, 50));
	uint8_t b[18];
	frame(b, 2);
	CHECK(d.load(915000000, b, 18));
	CHECK(r.runUntil(isArmed<D>, 20));
	CHECK(d.fire());
	bool seen = false;
	for (int i = 0; i < 30 && !seen; ++i) {
		const bool before = chip.nIrq();
		r.run(1);
		if (before && !chip.nIrq()) d.onIrq();
		uint32_t ms;
		seen = d.takeSent(&ms);
	}
	CHECK(seen);
	CHECK(chip.nIrq());   // read, so cleared
}

static void testNoPins() {
	typedef spirit1<sim::Spirit1Bus> D;
	sim::Spirit1 chip;
	chip.setReg(kMod1, 0x99);   // something to reset
	D d(davisParam(nullptr), chip);
	Rig<D> r(chip, d);
	CHECK(r.runUntil(isReady<D>, 50));
	CHECK(chip.badCmds == 0);
	CHECK(sendOne(r, 910000000, 5));
	CHECK(chip.sent.size() == 1 && chip.sent[0].vcoOk);
}

// The driver with its transport in reach.
struct TD : spirit1<sim::Spirit1Bus> {
	TD(const spirit1_param_t& p, sim::Spirit1& c) : spirit1<sim::Spirit1Bus>(p, c) {}
	void failNext(int n) { this->sim::Spirit1Bus::failNext = n; }
};

static void testFaults() {
	typedef TD D;
	{   // no chip: DEVICE_INFO 00 00 (and no READY): fails, retries
		sim::Spirit1 chip;
		chip.absent = true;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isFailed<D>, 100));
		CHECK(!d.ready());
		chip.absent = false;
		CHECK(r.runUntil(isReady<D>, 1200));
		CHECK(d.stats().faults >= 1);
	}
	{   // DEVICE_INFO FF FF: refused
		sim::Spirit1 chip;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		chip.deviceInfo = 0xFFFF;
		chip.reset();
		CHECK(r.runUntil(isFailed<D>, 100));
		CHECK(!d.ready());
		chip.deviceInfo = 0x0130;
		CHECK(r.runUntil(isReady<D>, 1200));
	}
	{   // the VCO never locks
		sim::Spirit1 chip;
		chip.lockFails = true;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isFailed<D>, 100));
		CHECK(d.stats().lockFails == 1);
		chip.lockFails = false;
		CHECK(r.runUntil(isReady<D>, 1200));
	}
	{   // TX never ends
		sim::Spirit1 chip;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		chip.neverSent = true;
		uint8_t b[18];
		frame(b, 3);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isArmed<D>, 20));
		CHECK(d.fire());
		r.run(40);
		CHECK(!d.failed());
		CHECK(r.runUntil(isFailed<D>, 40));   // air time (8 ms) + 50 ms
		uint32_t ms;
		CHECK(!d.takeSent(&ms));
		chip.neverSent = false;
		CHECK(r.runUntil(isReady<D>, 1200));
		CHECK(sendOne(r, 915000000, 4));
		CHECK(last(chip).vcoOk);   // calibrated again after the restart
	}
	{   // TX_FIFO_ERROR raised as each packet ends: sent, counted, no fault
		sim::Spirit1 chip;
		chip.fifoErrorAtEnd = true;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		for (uint8_t k = 0; k < 3; ++k) CHECK(sendOne(r, 915000000 + k * 500000u, k));
		CHECK(d.stats().faults == 0);
		CHECK(d.stats().sent == 3);
		CHECK(d.stats().txFifoErrors == 3);
		CHECK(chip.sent.size() == 3);
	}
	{   // TX_FIFO_ERROR alone first (the chip READY), TX_DATA_SENT 2 ms later,
		// the status read on nIRQ's edge in between: sent, no fault (the
		// board's two faults in 260 packets, 2026-12-06)
		sim::Spirit1 chip;
		chip.fifoErrorLeadUs = 2000;
		sim::Spirit1Pins pins(chip);
		spirit1_param_t p = davisParam(&pins);
		p.irqPin = true;
		p.pollMs = 50;
		D d(p, chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		int sent = 0;
		for (uint8_t k = 0; k < 3; ++k) {
			uint8_t b[18];
			frame(b, k);
			CHECK(d.load(915000000 + k * 500000u, b, 18));
			CHECK(r.runUntil(isArmed<D>, 20));
			CHECK(d.fire());
			bool seen = false;
			for (int i = 0; i < 40 && !seen; ++i) {
				const bool before = chip.nIrq();
				r.run(1);
				if (before && !chip.nIrq()) d.onIrq();
				uint32_t ms;
				seen = d.takeSent(&ms);
			}
			sent += seen;
		}
		CHECK(sent == 3);
		CHECK(d.stats().faults == 0);
		CHECK(d.stats().sent == 3);
		CHECK(d.stats().txFifoErrors == 3);
	}
	{   // TX_FIFO_ERROR and never TX_DATA_SENT: fails at the air time's timeout
		sim::Spirit1 chip;
		chip.fifoErrorLeadUs = 2000;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		chip.neverSent = true;   // the lead still fires: neverSent only stops endTx()
		uint8_t b[18];
		frame(b, 5);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isArmed<D>, 20));
		CHECK(d.fire());
		r.run(20);
		CHECK(!d.failed());
		CHECK(r.runUntil(isFailed<D>, 60));
	}
	{   // a fault records where it was
		sim::Spirit1 chip;
		chip.lockFails = true;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isFailed<D>, 100));
		CHECK(d.stats().failState == spirit1_wait_ops);
		CHECK(d.stats().failOpKind == 4);   // a Wait
		CHECK((d.stats().failMc >> 1) == spirit::kStateLockWon);
	}
	{   // TX_DATA_SENT but still in TX
		sim::Spirit1 chip;
		chip.stayTx = true;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		uint8_t b[18];
		frame(b, 3);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isArmed<D>, 20));
		CHECK(d.fire());
		CHECK(r.runUntil(isFailed<D>, 60));
	}
	{   // the length register lost: the FIFO is short
		sim::Spirit1 chip;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		CHECK(r.runUntil(isReady<D>, 50));
		chip.setReg(kPcktLen1 + 1, 40);
		uint8_t b[18];
		frame(b, 3);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isArmed<D>, 20));
		CHECK(d.fire());
		r.run(20);
		CHECK(!d.failed());   // TX_FIFO_ERROR alone isn't a fault: no TX_DATA_SENT by the timeout is
		CHECK(r.runUntil(isFailed<D>, 50));
		CHECK(chip.sent.empty());
		CHECK(r.runUntil(isReady<D>, 1200));   // restarted: PCKTLEN written again
		CHECK(sendOne(r, 915000000, 4));
	}
	{   // refused, then stuck, then failing transfers
		sim::Spirit1 chip;
		sim::Spirit1Pins pins(chip);
		D d(davisParam(&pins), chip);
		Rig<D> r(chip, d);
		chip.refuse = true;
		CHECK(r.runUntil(isFailed<D>, 200));
		chip.refuse = false;
		CHECK(r.runUntil(isReady<D>, 1200));
		chip.stuck = true;
		uint8_t b[18];
		frame(b, 3);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isFailed<D>, 200));
		r.run(1500);
		CHECK(d.failed());                     // waits for the transfer to land
		chip.stuck = false;
		CHECK(r.runUntil(isReady<D>, 1200));
		d.failNext(1);
		CHECK(d.load(915000000, b, 18));
		CHECK(r.runUntil(isFailed<D>, 10));
		CHECK(r.runUntil(isReady<D>, 1200));
		CHECK(sendOne(r, 915000000, 4));
	}
}

static void testRealSpi() {
	typedef spirit1<sim::Spirit1Spi> D;
	sim::Spirit1 chip;
	sim::Spirit1Pins pins(chip);
	D d(davisParam(&pins), chip);
	Rig<D> r(chip, d);
	CHECK(r.runUntil(isReady<D>, 50));
	CHECK(chip.badCmds == 0);
	for (int i = 0; i < 5; ++i) CHECK(sendOne(r, 902355835u + (uint32_t)i * 2600000u, (uint8_t)i));
	CHECK(chip.sent.size() == 5);
	for (auto& p : chip.sent) CHECK(p.vcoOk);
}

static void testRollover() {
	typedef spirit1<sim::Spirit1Bus> D;
	sim::Spirit1 chip;
	sim::Spirit1Pins pins(chip);
	D d(davisParam(&pins), chip);
	Rig<D> r(chip, d, 0xFFFFFFF0u);
	CHECK(r.runUntil(isReady<D>, 50));
	for (int i = 0; i < 4; ++i) CHECK(sendOne(r, 915000000u + (uint32_t)i * 500000u, (uint8_t)i));
	CHECK(d.stats().faults == 0);
}

int main() {
	setvbuf(stdout, nullptr, _IONBF, 0);
	testStartup();
	testSend();
	testIrqPin();
	testNoPins();
	testFaults();
	testRealSpi();
	testRollover();
	std::printf("spirit1_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
