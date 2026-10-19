// bxcan_test: Stm32BxCan over ST's real HAL CAN driver (stm32l4xx_hal_can.c,
// compiled as C++ from STM32L4_HAL_DIR), over a simulated bxCAN
// (test/stm32/sim/SimBxCan.h), on the simulated bus with simulated MCP2515s
// driven by mcp2515<T>. Built only with -DSTM32L4_HAL_DIR=<stm32l4xx_hal_driver>.
// From iCan/test, with H that folder:
//   g++ -std=gnu++17 -Istm32/sim -Isim -Istub -I../inc -I../mcp2515/inc -I../hw/stm32/inc -I$H/Inc -I../../iTransport/itransport/inc -I../../isensor/inc bxcan_test.cpp ../hw/stm32/src/Stm32BxCan.cpp ../hw/stm32/src/Stm32CanItCallbacks.cpp stm32/sim/stm32_hal_sim.cpp -x c++ $H/Src/stm32l4xx_hal_can.c -x none ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o bxcan_test

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <memory>
#include <functional>
#include <algorithm>
#include "SimMcp2515.h"
#include "SimBxCan.h"
#include "stm32_hal_sim.h"
#include "xStm32BxCan.h"
#include "mcp2515.h"

using namespace sim;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- nodes ----
struct BxNode {
	BxCan chip;
	CAN_HandleTypeDef hcan;
	std::unique_ptr<Stm32BxCan> drv;
	bool irqMasked = false;   // the CAN interrupts held off
	std::vector<can::Frame> got;
	bool app = true;          // the application reads what arrives
	explicit BxNode(uint32_t pclk) : chip(pclk) {
		memset(&hcan, 0, sizeof hcan);
		hcan.Instance = &chip.regs;
		drv.reset(new Stm32BxCan(&hcan, pclk));
	}
};

struct McpNode {
	Mcp2515 chip;
	mcp2515<McpBus> drv;
	bool intWasLow = false;
	std::vector<can::Frame> got;
	explicit McpNode(uint32_t osc) : chip(osc), drv(param(osc), chip) {}
	static mcp2515_param_t param(uint32_t osc) {
		mcp2515_param_t p = mcp2515_default_param(osc);
		p.intPin = true;
		p.pollMs = 10;
		return p;
	}
};

// Each ms is 100 steps of 10 us: the bus moves on, pending CAN interrupts
// run HAL_CAN_IRQHandler(), each driver's main() runs once. Then the
// applications take what arrived.
struct World {
	CanBus bus;
	uint32_t now = 0;
	uint64_t simUs = 0;
	std::vector<BxNode*> bx;
	std::vector<McpNode*> mcp;
	void add(BxNode& n) { bus.attach(n.chip); bx.push_back(&n); }
	void add(McpNode& n) { bus.attach(n.chip); mcp.push_back(&n); }
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			++now;
			g_simMs = now;
			for (int k = 0; k < 100; ++k) {
				simUs += 10;
				bus.advance(simUs);
				for (BxNode* n : bx) {
					n->chip.nowUs = simUs;
					for (int guard = 0; guard < 8 && !n->irqMasked && n->chip.irqPending(); ++guard) HAL_CAN_IRQHandler(&n->hcan);
					n->drv->main(now);
				}
				for (McpNode* n : mcp) {
					n->chip.nowUs = simUs;
					const bool low = n->chip.intLow();
					if (low && !n->intWasLow) n->drv.onInt(now);
					n->intWasLow = low;
					n->drv.main(now);
				}
			}
			can::Frame f;
			for (BxNode* n : bx) while (n->app && n->drv->receive(&f)) n->got.push_back(f);
			for (McpNode* n : mcp) while (n->drv.receive(&f)) n->got.push_back(f);
		}
	}
};

static can::Frame mk(uint32_t id, bool ext, uint8_t dlc, uint8_t seed, bool rtr = false) {
	uint8_t d[8];
	for (int i = 0; i < 8; ++i) d[i] = (uint8_t)(seed * 31 + i * 7 + 1);
	can::Frame f = can::frame(id, ext, d, dlc);
	f.rtr = rtr;
	return f;
}

static bool sameFrame(const can::Frame& a, const can::Frame& b) {
	return a.id == b.id && a.extended == b.extended && a.rtr == b.rtr && a.dlc == b.dlc &&
	       (a.rtr || memcmp(a.data, b.data, a.dlc) == 0);
}

// ---- bit timing ----
static void timingTests() {
	std::printf("bit timing\n");
	using namespace bxcan;
	const uint32_t clocks[] = {80000000, 42000000, 45000000, 30000000, 36000000, 54000000};
	const uint32_t rates[] = {125000, 250000, 500000, 1000000};
	bool exact = true, limits = true, all = true;
	for (uint32_t c : clocks) for (uint32_t r : rates) {
		Timing t;
		if (!computeTiming(c, r, 875, &t)) { all = false; std::printf("        %u Hz can't make %u\n", c, r); continue; }
		if ((uint64_t)t.prescaler * t.tq() * r != c) exact = false;
		if (!(t.prescaler >= 1 && t.prescaler <= 1024 && t.bs1 >= 1 && t.bs1 <= 16 && t.bs2 >= 2 && t.bs2 <= 8 &&
		      t.tq() >= 8 && t.tq() <= 25 && t.bs1 + 1 >= t.bs2)) limits = false;
	}
	check(all, "80, 42, 45, 30, 36 and 54 MHz make 125k, 250k, 500k and 1M");
	check(exact && limits, "each exactly, within the BTR's limits, 8..25 TQ, BS2 at least 2");
	Timing t;
	computeTiming(80000000, 500000, 875, &t);
	check(t.prescaler == 10 && t.tq() == 16 && t.samplePoint() == 875, "80 MHz (L432, L476), 500k: prescaler 10, 16 TQ, 87.5 %");
	check(!computeTiming(80000000, 83333, 875, &t), "80 MHz can't make 83.333k exactly: refused");
}

// ---- startup ----
static void startupTest() {
	std::printf("startup over ST's HAL\n");
	World w;
	BxNode n(80000000);
	w.add(n);
	const int inits = g_mspInits;
	w.run(5);
	check(n.drv->state() == can::State::Stopped && g_mspInits == inits, "stopped, the HAL untouched, until start()");
	check(n.drv->start(can::defaultConfig(500000)), "start(500k) accepted");
	w.run(5);
	check(n.drv->state() == can::State::ErrorActive && n.chip.running(), "error-active, out of initialisation mode");
	check(HAL_CAN_GetState(&n.hcan) == HAL_CAN_STATE_LISTENING && g_mspInits == inits + 1, "the HAL says listening; MspInit ran once");
	check(n.chip.bitrate() == 500000 && !(n.chip.regs.BTR.v & 0xC0000000u), "BTR: 500 kbit/s, normal mode");
	const uint32_t btr = n.chip.regs.BTR.v;
	const uint32_t ts1 = ((btr >> 16) & 0xFu) + 1, ts2 = ((btr >> 20) & 0x7u) + 1, sjw = ((btr >> 24) & 0x3u) + 1;
	check(ts1 == 13 && ts2 == 2 && sjw == 1 && (btr & 0x3FFu) == 9, "BTR: prescaler 10, BS1 13, BS2 2, SJW 1: sampled at 87.5 %");
	const uint32_t mcr = n.chip.regs.MCR.v;
	check(!(mcr & 0x40u) && !(mcr & 0x10u) && (mcr & 0x4u) && !(mcr & 0x8u) && !(mcr & 0x80u),
	      "MCR: ABOM off, NART off (retransmit), TXFP on (inOrder), RFLM off, TTCM off");
	const uint32_t ier = n.chip.regs.IER.v;
	check(ier == (0x1u | 0x2u | 0x8u | 0x100u | 0x200u | 0x400u | 0x8000u),
	      "IER: TX empty, FIFO0 pending and overrun, warning, passive, bus-off, error; no LEC");
	check((n.chip.regs.FA1R.v & 1u) && (n.chip.regs.FS1R.v & 1u) && !(n.chip.regs.FM1R.v & 1u) && !(n.chip.regs.FFA1R.v & 1u) &&
	      n.chip.regs.sFilterRegister[0].FR2.v == 0, "filter bank 0: active, 32 bit, mask 0, FIFO 0");
}

// ---- exchanges ----
static void exchange(const char* name, World& w, can::iCan& a, std::vector<can::Frame>& gotByB,
                     can::iCan& b, std::vector<can::Frame>& gotByA) {
	std::printf("%s\n", name);
	std::vector<can::Frame> sentA, sentB;
	for (uint8_t i = 0; i <= 8; ++i) sentA.push_back(mk(0x100 + i, false, i, i));
	for (uint8_t i = 0; i < 5; ++i) sentB.push_back(mk(0x1234567u + i, true, 8, (uint8_t)(i + 40)));
	sentA.push_back(mk(0x7FF, false, 3, 0, true));
	sentB.push_back(mk(0x1FFFFFFF, true, 8, 0, true));
	sentA.push_back(mk(0x000, false, 8, 99));
	size_t ia = 0, ib = 0;
	for (int ms = 0; ms < 300 && (ia < sentA.size() || ib < sentB.size()); ++ms) {
		if (ia < sentA.size() && a.send(sentA[ia])) ++ia;
		if (ib < sentB.size() && b.send(sentB[ib])) ++ib;
		w.run(1);
	}
	w.run(20);
	bool aOk = gotByB.size() == sentA.size(), bOk = gotByA.size() == sentB.size();
	for (size_t i = 0; aOk && i < sentA.size(); ++i) aOk = sameFrame(gotByB[i], sentA[i]);
	for (size_t i = 0; bOk && i < sentB.size(); ++i) bOk = sameFrame(gotByA[i], sentB[i]);
	check(aOk, "standard frames of 0..8 bytes, a remote frame, id 0x000: all received, in order, exactly");
	check(bOk, "extended frames and an extended remote frame, id 0x1FFFFFFF: all received, in order, exactly");
	check(a.stats().txFrames == sentA.size() && b.stats().txFrames == sentB.size() && w.bus.errorFrames == 0,
	      "every frame counted sent once; no error frames");
}

static void exchangeTests() {
	{
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		a.drv->start(can::defaultConfig(500000));
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		exchange("bxCAN (80 MHz) and an MCP2515 (16 MHz) at 500 kbit/s", w, *a.drv, m.got, m.drv, a.got);
	}
	{
		World w;
		BxNode a(80000000);
		McpNode m(8000000);
		w.add(a); w.add(m);
		a.drv->start(can::defaultConfig(125000));
		m.drv.start(can::defaultConfig(125000));
		w.run(30);
		exchange("bxCAN and an MCP2515 (8 MHz, the SparkFun shield has 16) at 125 kbit/s", w, *a.drv, m.got, m.drv, a.got);
	}
	{
		World w;
		BxNode a(80000000), b(42000000);
		w.add(a); w.add(b);
		a.drv->start(can::defaultConfig(1000000));
		b.drv->start(can::defaultConfig(1000000));
		w.run(30);
		exchange("two bxCANs (80 MHz and 42 MHz PCLK1) at 1 Mbit/s", w, *a.drv, b.got, *b.drv, a.got);
	}
}

// ---- order, load, overrun ----
static void orderTests() {
	std::printf("frames sent in order (TXFP), or by identifier\n");
	for (int inOrder = 1; inOrder >= 0; --inOrder) {
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		can::Config c = can::defaultConfig(125000);
		c.inOrder = inOrder != 0;
		a.drv->start(c);
		m.drv.start(can::defaultConfig(125000));
		w.run(30);
		check(((a.chip.regs.MCR.v & 0x4u) != 0) == (inOrder != 0), inOrder ? "TXFP set" : "TXFP clear");
		const uint32_t ids[6] = {0x600, 0x500, 0x400, 0x300, 0x200, 0x100};
		for (uint32_t id : ids) a.drv->send(mk(id, false, 8, 1));
		w.run(60);
		bool ordered = m.got.size() == 6;
		for (size_t i = 0; ordered && i < 6; ++i) if (m.got[i].id != ids[i]) ordered = false;
		std::vector<uint32_t> got;
		for (auto& f : m.got) got.push_back(f.id);
		if (inOrder) check(ordered, "inOrder: 6 frames, descending ids, arrive in the order sent (three mailboxes)");
		else {
			char m[160];
			std::snprintf(m, sizeof m, "not inOrder: all 6 arrive, lowest id first among those waiting (%x %x %x %x %x %x)",
			              got.size() > 0 ? got[0] : 0, got.size() > 1 ? got[1] : 0, got.size() > 2 ? got[2] : 0,
			              got.size() > 3 ? got[3] : 0, got.size() > 4 ? got[4] : 0, got.size() > 5 ? got[5] : 0);
			check(got.size() == 6 && !ordered, m);
		}
	}
	std::printf("receiving under load\n");
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.drv->start(can::defaultConfig(1000000));
		w.run(10);
		for (int i = 0; i < 300; ++i) {
			CanBus::Raw r = {};
			r.id = (uint32_t)i & 0x7FF; r.dlc = (uint8_t)(i % 9); r.bitrate = 1000000;
			w.bus.rawQueue.push_back(r);
		}
		w.run(60);
		bool ordered = a.got.size() == 300;
		for (size_t i = 1; ordered && i < a.got.size(); ++i) if (a.got[i].id != a.got[i - 1].id + 1) ordered = false;
		char m[120];
		std::snprintf(m, sizeof m, "300 frames of 0..8 bytes back to back at 1 Mbit/s: %u received, in order, %u overruns",
		              (unsigned)a.got.size(), (unsigned)a.chip.overruns);
		check(ordered && a.chip.overruns == 0, m);
	}
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		a.irqMasked = true;   // the CAN interrupts held off: FIFO 0 overruns
		for (int i = 0; i < 6; ++i) { CanBus::Raw r = {}; r.id = 0x10 + i; r.dlc = 1; r.bitrate = 500000; w.bus.rawQueue.push_back(r); }
		w.run(5);
		a.irqMasked = false;
		w.run(5);
		char m[140];
		std::snprintf(m, sizeof m, "interrupts held off: 3 kept in FIFO 0 (%u), the overrun counted (%u)",
		              (unsigned)a.got.size(), (unsigned)a.drv->stats().rxOverflows);
		check(a.got.size() == 3 && a.drv->stats().rxOverflows == 1 && a.chip.overruns == 3, m);
		check(a.got.size() == 3 && a.got[2].id == 0x15, "RFLM 0: the newest replaced the last in the FIFO");
	}
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.app = false;   // nobody reads
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		for (int i = 0; i < 40; ++i) { CanBus::Raw r = {}; r.id = (uint32_t)i; r.dlc = 0; r.bitrate = 500000; w.bus.rawQueue.push_back(r); }
		w.run(20);
		check(a.drv->stats().rxFrames == 32 && a.drv->stats().rxDropped == 8, "the 32 frame queue full: 8 counted as dropped");
	}
}

// ---- modes ----
static void modeTests() {
	std::printf("loopback (silent loopback)\n");
	{
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		can::Config c = can::defaultConfig(500000);
		c.mode = can::Mode::Loopback;
		a.drv->start(c);
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		check((a.chip.regs.BTR.v & 0xC0000000u) == 0xC0000000u, "BTR: LBKM and SILM");
		for (uint8_t i = 0; i < 5; ++i) { a.drv->send(mk(0x300 + i, false, 4, i)); w.run(2); }
		w.run(5);
		check(a.got.size() == 5 && a.got[4].id == 0x304 && m.got.empty() && w.bus.frames == 0, "its own frames come back; nothing on the bus");
	}
	std::printf("listen-only (silent)\n");
	{
		World w;
		BxNode l(80000000);
		McpNode a(16000000), b(16000000);
		w.add(l); w.add(a); w.add(b);
		can::Config c = can::defaultConfig(500000);
		c.mode = can::Mode::ListenOnly;
		l.drv->start(c);
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		check((l.chip.regs.BTR.v & 0xC0000000u) == 0x80000000u && !l.drv->send(mk(1, false, 0, 0)), "BTR: SILM; send() refused");
		a.drv.send(mk(0x10, false, 2, 1));
		w.run(5);
		check(l.got.size() == 1 && b.got.size() == 1, "it hears a frame another node acknowledges");
	}
	std::printf("alone on the bus\n");
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		a.drv->send(mk(0x55, false, 8, 3));
		w.run(1500);
		char m[120];
		std::snprintf(m, sizeof m, "no ACK: TEC %u, error-passive, not bus-off", a.drv->txErrorCount());
		check(a.drv->state() == can::State::ErrorPassive && a.drv->txErrorCount() >= 128 && a.drv->stats().busOffs == 0, m);
		check(a.drv->txPending() == 1, "the frame is still in its mailbox");
	}
}

// ---- bus-off, faults, requests ----
static void busOffTests() {
	std::printf("bus-off\n");
	{
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		a.drv->start(can::defaultConfig(500000));
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		w.bus.noise = 40;
		a.drv->send(mk(0x123, false, 8, 1));
		a.drv->send(mk(0x124, false, 8, 2));
		w.run(50);
		check(a.drv->state() == can::State::BusOff && a.drv->stats().busOffs == 1, "TEC over 255: bus-off");
		check(a.chip.initMode() && HAL_CAN_GetState(&a.hcan) == HAL_CAN_STATE_READY, "the peripheral is in initialisation mode, off the bus");
		check(a.drv->txPending() == 0 && !a.drv->send(mk(1, false, 0, 0)), "mailboxes aborted, queue dropped, send() refused");
		w.run(3000);
		check(a.drv->state() == can::State::BusOff && m.got.empty(), "3 s later still off, nothing sent");
		check(a.drv->start(can::defaultConfig(500000)), "start() again");
		w.run(10);
		check(a.drv->state() == can::State::ErrorActive, "on the bus, error-active");
		a.drv->send(mk(0x77, false, 1, 9));
		w.run(5);
		check(!m.got.empty() && m.got.back().id == 0x77, "and its frames get through");
	}
	{
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		can::Config c = can::defaultConfig(500000);
		c.autoRestart = true;
		c.busOffRestartMs = 500;
		a.drv->start(c);
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		w.bus.noise = 40;
		a.drv->send(mk(0x123, false, 8, 1));
		w.run(50);
		const bool off = a.drv->state() == can::State::BusOff;
		w.run(400);
		const bool stillOff = a.drv->state() == can::State::BusOff;
		w.run(150);
		check(off && stillOff && a.drv->state() == can::State::ErrorActive && a.drv->stats().restarts == 1,
		      "autoRestart: off for busOffRestartMs (500 ms), then on again by itself");
	}
	std::printf("the HAL fails\n");
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.chip.initStuck = true;
		a.drv->start(can::defaultConfig(500000));
		w.run(20);
		check(a.drv->state() == can::State::Fault && a.drv->stats().faults == 1 &&
		      (a.hcan.ErrorCode & HAL_CAN_ERROR_TIMEOUT), "INAK never comes: HAL_CAN_Init times out, a fault");
		w.run(2100);
		check(a.drv->stats().faults == 3, "tried again every second");
		a.chip.initStuck = false;
		w.run(1100);
		check(a.drv->state() == can::State::ErrorActive, "and on the bus once it answers");
		a.chip.syncStuck = true;
		a.drv->start(can::defaultConfig(250000));
		w.run(20);
		check(a.drv->state() == can::State::Fault, "never leaves initialisation mode: HAL_CAN_Start times out, a fault");
		a.chip.syncStuck = false;
		w.run(1100);
		check(a.drv->state() == can::State::ErrorActive && a.chip.bitrate() == 250000, "recovered, at the new bit rate");
	}
	std::printf("the peripheral stopped behind the driver's back\n");
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		HAL_CAN_Stop(&a.hcan);   // something else stopped it
		w.run(15);
		check(a.drv->state() == can::State::Fault && a.drv->stats().faults == 1, "seen within the 10 ms poll: a fault");
		w.run(1000);
		check(a.drv->state() == can::State::ErrorActive && a.drv->stats().restarts == 1, "configured again a second later");
	}
	std::printf("stop(), refusals, the queue\n");
	{
		World w;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		a.drv->start(can::defaultConfig(500000));
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		a.drv->stop();
		w.run(2);
		check(a.drv->state() == can::State::Stopped && a.chip.initMode(), "stop(): initialisation mode");
		check(!a.drv->start(can::defaultConfig(83333)), "a bit rate PCLK1 can't make is refused at once");
		check(!a.drv->send(mk(0x800, false, 1, 0)), "stopped: send() refused");
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		check(!a.drv->send(mk(0x800, false, 1, 0)) && !a.drv->send(mk(0x1, false, 9, 0)), "an 11 bit id over 0x7FF, or 9 bytes, refused");
		int accepted = 0;
		for (int i = 0; i < 20; ++i) if (a.drv->send(mk(0x10, false, 8, 1))) ++accepted;
		check(accepted == 8, "the TX queue takes 8, then says no");
		w.run(20);
		check(m.got.size() == 8 && a.drv->txPending() == 0, "and all 8 go");
	}
	std::printf("a DLC over 8 from another node\n");
	{
		World w;
		BxNode a(80000000);
		w.add(a);
		a.drv->start(can::defaultConfig(500000));
		w.run(10);
		CanBus::Raw r = {};
		r.id = 0x99; r.dlc = 15; r.bitrate = 500000;
		for (int k = 0; k < 8; ++k) r.data[k] = (uint8_t)(0xA0 + k);
		w.bus.rawQueue.push_back(r);
		w.run(5);
		check(a.got.size() == 1 && a.got[0].dlc == 8 && a.got[0].data[7] == 0xA7, "DLC 15 is read as 8 bytes (the HAL clamps it)");
	}
	std::printf("tick counter rollover\n");
	{
		World w;
		w.now = 0xFFFFFFFFu - 1500;
		BxNode a(80000000);
		McpNode m(16000000);
		w.add(a); w.add(m);
		a.drv->start(can::defaultConfig(500000));
		m.drv.start(can::defaultConfig(500000));
		w.run(30);
		int sent = 0;
		for (int ms = 0; ms < 3000; ms += 100) { if (a.drv->send(mk(0x10 + ms / 100, false, 4, 1))) ++sent; w.run(100); }
		check(m.got.size() == (size_t)sent && a.drv->stats().faults == 0 && a.drv->state() == can::State::ErrorActive,
		      "frames and polls carry on across the wrap");
	}
}

static void rtosTest() {
	std::printf("xStm32BxCan: sleeps under an OS\n");
	g_rtos = SimRtos();
	static int me;
	g_rtos.current = &me;
	BxCan chip(80000000);
	CAN_HandleTypeDef h;
	memset(&h, 0, sizeof h);
	h.Instance = &chip.regs;
	xStm32BxCan d(&h, 80000000);
	d.start(can::defaultConfig(500000));
	for (uint32_t t = 1; t < 100; ++t) { g_simMs = t; d.main(t); }
	check(d.state() == can::State::ErrorActive && g_rtos.blocks > 0 && g_rtos.lastTimeout >= 1 && g_rtos.lastTimeout <= 10,
	      "on the bus; the thread sleeps between polls (at most 10 ms)");
	const int sets = g_rtos.sets;
	d.send(mk(1, false, 1, 1));
	check(g_rtos.sets == sets + 1, "send() wakes it");
}

int main() {
	timingTests();
	startupTest();
	exchangeTests();
	orderTests();
	modeTests();
	busOffTests();
	rtosTest();
	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
