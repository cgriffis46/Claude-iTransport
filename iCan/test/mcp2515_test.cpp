// mcp2515_test: mcp2515<T> against simulated MCP2515s on a simulated CAN
// bus (test/sim/SimMcp2515.h), over a bare iBlockTransport and over
// itransport's real SpiBlockTransport.
//
// From iCan/test:
//   g++ -std=gnu++17 -Wall -Wextra -I../inc -I../mcp2515/inc -Isim -Istub -I../../iTransport/itransport/inc -I../../isensor/inc mcp2515_test.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o mcp2515_test

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <memory>
#include <algorithm>
#include <functional>
#include "SimMcp2515.h"
#include "xmcp2515.h"

using namespace sim;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- a node: a chip, its transport and its driver ----
template <typename TTransport>
struct Node {
	Mcp2515 chip;
	mcp2515<TTransport> drv;
	bool intWired;
	bool intWasLow = false;
	std::vector<can::Frame> got;
	Node(uint32_t osc, bool intPin, uint8_t pollMs = 1)
		: chip(osc), drv(param(osc, intPin, pollMs), chip), intWired(intPin) {}
	Node(uint32_t osc, const mcp2515_param_t& p) : chip(osc), drv(p, chip), intWired(p.intPin) {}
	static mcp2515_param_t param(uint32_t osc, bool intPin, uint8_t pollMs) {
		mcp2515_param_t p = mcp2515_default_param(osc);
		p.intPin = intPin;
		p.pollMs = intPin ? 10 : pollMs;
		return p;
	}
};

// The world: a bus, nodes, and time. The drivers see a 32 bit ms counter
// (which may wrap); the simulation keeps its own 64 bit us clock. Each ms
// is 100 steps of 10 us: the bus moves on, INT's falling edges reach the
// drivers, and each driver's main() runs once (a thread that takes about
// 10 us a transfer step: an assumption, not a measurement). Then the
// application takes what was received.
struct World {
	CanBus bus;
	uint32_t now = 0;      // the drivers' ms
	uint64_t simUs = 0;    // the simulation's
	struct Hook { std::function<void(uint32_t, uint64_t)> step; std::function<void()> app; };
	std::vector<Hook> hooks;
	template <typename N> void add(N& n) {
		bus.attach(n.chip);
		hooks.push_back(Hook{
			[&n](uint32_t t, uint64_t us) {
				n.chip.nowUs = us;
				const bool low = n.chip.intLow();
				if (n.intWired && low && !n.intWasLow) n.drv.onInt(t);
				n.intWasLow = low;
				n.drv.main(t);
			},
			[&n]() { can::Frame f; while (n.drv.receive(&f)) n.got.push_back(f); }});
	}
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i) {
			++now;
			for (int k = 0; k < 100; ++k) {
				simUs += 10;
				bus.advance(simUs);
				for (auto& h : hooks) h.step(now, simUs);
			}
			for (auto& h : hooks) h.app();
		}
	}
};

static bool sameFrame(const can::Frame& a, const can::Frame& b) {
	return a.id == b.id && a.extended == b.extended && a.rtr == b.rtr && a.dlc == b.dlc &&
	       (a.rtr || memcmp(a.data, b.data, a.dlc) == 0);
}

static can::Frame mk(uint32_t id, bool ext, uint8_t dlc, uint8_t seed, bool rtr = false) {
	uint8_t d[8];
	for (int i = 0; i < 8; ++i) d[i] = (uint8_t)(seed * 31 + i * 7 + 1);
	can::Frame f = can::frame(id, ext, d, dlc);
	f.rtr = rtr;
	return f;
}

// ---- bit timing ----
static void timingTests() {
	std::printf("bit timing\n");
	using namespace mcp251x;
	struct Case { uint32_t osc, rate; bool ok; };
	const Case cases[] = {
		{8000000, 125000, true}, {8000000, 250000, true}, {8000000, 500000, true}, {8000000, 1000000, false},
		{16000000, 125000, true}, {16000000, 250000, true}, {16000000, 500000, true}, {16000000, 1000000, true},
		{20000000, 125000, true}, {20000000, 250000, true}, {20000000, 500000, true}, {20000000, 1000000, true},
		{8000000, 83333, false}, {16000000, 50000, true}, {16000000, 100000, true}, {16000000, 800000, true},
	};
	bool allRight = true, allExact = true, allLimits = true;
	for (const Case& c : cases) {
		Timing t;
		const bool ok = computeTiming(c.osc, c.rate, 875, &t);
		if (ok != c.ok) { allRight = false; std::printf("        %u Hz %u bit/s: %s\n", c.osc, c.rate, ok ? "made" : "refused"); }
		if (!ok) continue;
		if (bitrateOf(t.cnf1(), t.cnf2(), t.cnf3(), c.osc) != c.rate) allExact = false;
		const bool lim = t.propSeg >= 1 && t.propSeg <= 8 && t.ps1 >= 1 && t.ps1 <= 8 && t.ps2 >= 2 && t.ps2 <= 8 &&
		                 t.propSeg + t.ps1 >= t.ps2 && t.ps2 > t.sjw && t.prescaler >= 1 && t.prescaler <= 64;
		if (!lim) allLimits = false;
	}
	check(allRight, "8 MHz makes 125k, 250k and 500k but not 1M (4 TQ a bit); 16 and 20 MHz make all four");
	check(allExact, "every timing made gives the bit rate exactly");
	check(allLimits, "every timing is within the datasheet's limits (section 5.3)");
	Timing t;
	computeTiming(16000000, 500000, 875, &t);
	check(t.tq() == 16 && t.samplePoint() == 875, "16 MHz, 500k: 16 TQ, sampled at 87.5 %");
	computeTiming(8000000, 500000, 875, &t);
	char w[120];
	std::snprintf(w, sizeof w, "8 MHz, 500k: 8 TQ, PS2 held at its 2 TQ minimum, so sampled at %u permille", t.samplePoint());
	check(t.tq() == 8 && t.ps2 == 2 && t.samplePoint() == 750, w);
	computeTiming(20000000, 125000, 700, &t);
	check(bitrateOf(t.cnf1(), t.cnf2(), t.cnf3(), 20000000) == 125000 && t.samplePoint() >= 650 && t.samplePoint() <= 750,
	      "20 MHz, 125k at 70 % (the datasheet's example: 60-70 %)");
	// arduino-mcp2515's tables, read by the simulator's CNF decoding: an
	// outside check on how the simulator (and so the tests) read CNF1..3.
	struct Ard { uint32_t osc, rate; uint8_t c1, c2, c3; };
	const Ard ard[] = {
		{8000000, 500000, 0x00, 0x90, 0x82}, {8000000, 250000, 0x00, 0xB1, 0x85}, {8000000, 125000, 0x01, 0xB1, 0x85},
		{16000000, 1000000, 0x00, 0xD0, 0x82}, {16000000, 500000, 0x00, 0xF0, 0x86}, {16000000, 250000, 0x41, 0xF1, 0x85},
		{16000000, 125000, 0x03, 0xF0, 0x86}, {20000000, 1000000, 0x00, 0xD9, 0x82}, {20000000, 500000, 0x00, 0xFA, 0x87},
		{20000000, 250000, 0x41, 0xFB, 0x86}, {20000000, 125000, 0x03, 0xFA, 0x87},
	};
	bool ardOk = true;
	for (const Ard& a : ard) if (bitrateOf(a.c1, a.c2, a.c3, a.osc) != a.rate) { ardOk = false; std::printf("        arduino %u %u\n", a.osc, a.rate); }
	check(ardOk, "arduino-mcp2515's CNF tables decode to their bit rates (11 of them)");
	check(!computeTiming(16000000, 500000, 400, &t) && !computeTiming(16000000, 0, 875, &t), "a silly sample point or a zero bit rate is refused");
}

// ---- startup ----
template <typename T>
static void startupTest(const char* name) {
	std::printf("%s\n", name);
	World w;
	Node<T> n(16000000, true);
	w.add(n);
	check(n.drv.state() == can::State::Stopped, "stopped until start()");
	w.run(20);
	check(n.chip.resets == 0, "nothing sent to the chip before start()");
	check(n.drv.start(can::defaultConfig(500000)), "start(500k) accepted");
	w.run(30);
	check(n.drv.state() == can::State::ErrorActive, "error-active, on the bus, within 30 ms");
	check(n.chip.resets == 1 && n.chip.earlyAccesses == 0, "one RESET, and no access during the oscillator start-up");
	char g[100];
	std::snprintf(g, sizeof g, "the next access comes %u us after RESET (kResetMs: 5 ms, as Linux waits)", (unsigned)n.chip.resetGapUs);
	check(n.chip.resetGapUs >= 5000, g);
	check(n.chip.mode() == mcp251x::kOpNormal && (n.chip.reg[0x0F] & 0x1F) == 0, "normal mode; CLKOUT, one-shot and ABAT off");
	check(n.chip.bitrate() == 500000, "the chip's CNF registers give 500 kbit/s");
	check(n.chip.reg[0x2B] == 0xBF, "CANINTE: RX0, RX1, TX0..2, ERR and MERR (0xBF)");
	check((n.chip.reg[0x60] & 0x64) == 0x64 && (n.chip.reg[0x70] & 0x60) == 0x60, "both RX buffers take every frame, RXB0 rolls over");
	check(n.chip.reg[0x0C] == 0 && n.chip.reg[0x0D] == 0, "RXnBF and TXnRTS pins off");
	check(n.chip.writesWhilePending == 0, "never writes a TX buffer that is still pending");
}

// ---- two nodes ----
template <typename T>
static void exchangeTest(const char* name, uint32_t rate) {
	std::printf("%s\n", name);
	World w;
	Node<T> a(16000000, true), b(8000000, true);
	w.add(a); w.add(b);
	a.drv.start(can::defaultConfig(rate));
	b.drv.start(can::defaultConfig(rate));
	w.run(30);
	check(a.drv.state() == can::State::ErrorActive && b.drv.state() == can::State::ErrorActive,
	      "both on the bus (one with a 16 MHz crystal, one with 8 MHz)");
	std::vector<can::Frame> sentA, sentB;
	for (uint8_t i = 0; i <= 8; ++i) sentA.push_back(mk(0x100 + i, false, i, i));
	for (uint8_t i = 0; i < 5; ++i) sentB.push_back(mk(0x1234567u + i, true, 8, (uint8_t)(i + 40)));
	sentA.push_back(mk(0x7FF, false, 3, 0, true));          // a standard remote frame
	sentB.push_back(mk(0x1FFFFFFF, true, 8, 0, true));      // an extended remote frame, highest id
	sentA.push_back(mk(0x000, false, 8, 99));
	size_t ia = 0, ib = 0;
	for (int ms = 0; ms < 200 && (ia < sentA.size() || ib < sentB.size()); ++ms) {
		if (ia < sentA.size() && a.drv.send(sentA[ia])) ++ia;
		if (ib < sentB.size() && b.drv.send(sentB[ib])) ++ib;
		w.run(1);
	}
	w.run(20);
	bool aOk = b.got.size() == sentA.size(), bOk = a.got.size() == sentB.size();
	for (size_t i = 0; aOk && i < sentA.size(); ++i) aOk = sameFrame(b.got[i], sentA[i]);
	for (size_t i = 0; bOk && i < sentB.size(); ++i) bOk = sameFrame(a.got[i], sentB[i]);
	check(aOk, "standard frames of 0..8 bytes, a remote frame, id 0x000: all received, in order, exactly");
	check(bOk, "extended frames, an extended remote frame with id 0x1FFFFFFF: all received, in order, exactly");
	check(a.drv.stats().txFrames == sentA.size() && b.drv.stats().txFrames == sentB.size(), "every frame counted sent once");
	check(a.drv.txPending() == 0 && b.drv.txPending() == 0, "nothing left pending");
	check(a.drv.stats().faults == 0 && b.drv.stats().faults == 0 && w.bus.errorFrames == 0, "no faults, no error frames");
	check(!b.got.empty() && b.got[0].ticks != 0, "received frames carry the interrupt's time");
}

// INT wired, the poll only a 200 ms backstop: a lost INT edge would show.
static mcp2515_param_t slowBackstop() {
	mcp2515_param_t p = mcp2515_default_param(16000000);
	p.intPin = true;
	p.pollMs = 200;
	return p;
}

// ---- receiving under load ----
static void loadTest() {
	std::printf("receiving under load: 300 frames back to back at 1 Mbit/s\n");
	for (int intPin = 1; intPin >= 0; --intPin) {
		World w;
		std::unique_ptr<Node<McpBus>> np(intPin ? new Node<McpBus>(16000000, slowBackstop()) : new Node<McpBus>(16000000, false, 1));
		Node<McpBus>& n = *np;
		w.add(n);
		n.drv.start(can::defaultConfig(1000000));
		w.run(30);
		for (int i = 0; i < 300; ++i) {
			CanBus::Raw r = {};
			r.id = (uint32_t)i & 0x7FF; r.dlc = 8; r.bitrate = 1000000;
			for (int k = 0; k < 8; ++k) r.data[k] = (uint8_t)(i + k);
			w.bus.rawQueue.push_back(r);
		}
		w.run(100);
		const can::Stats& s = n.drv.stats();
		char m[200];
		std::snprintf(m, sizeof m, "%s: %u received, %u lost in the chip (%u overflow events counted), %u dropped",
		              intPin ? "INT wired" : "polled every 1 ms", (unsigned)n.got.size(), (unsigned)n.chip.overflows,
		              (unsigned)s.rxOverflows, (unsigned)s.rxDropped);
		bool inOrder = true;
		for (size_t i = 1; i < n.got.size(); ++i) if (n.got[i].id <= n.got[i - 1].id) inOrder = false;
		check(n.got.size() + n.chip.overflows == 300 && inOrder && s.rxDropped == 0, m);
		if (intPin) check(n.chip.overflows == 0, "with INT (and a 200 ms backstop poll) none is lost at 1 Mbit/s (at 10 us a driver step)");
		else check(n.chip.overflows > 0 && s.rxOverflows == n.chip.overflowEvents,
		           "polling every 1 ms can't keep up at 1 Mbit/s: every overflow event is counted once, none hidden");
	}
}

// Frames of 0 bytes come every 47 us at 1 Mbit/s, faster than one service:
// INT stays low across it, and only reading again until nothing is pending
// lets the next edge come. With the poll a 200 ms backstop, a driver that
// waited for an edge would stall and lose nearly everything (1 of 300 when
// tried). Some are lost anyway at 10 us a driver step: the chip has two
// buffers.
static void shortFramesTest() {
	std::printf("receiving under load: 300 frames of 0 bytes back to back at 1 Mbit/s, INT wired\n");
	World w;
	Node<McpBus> n(16000000, slowBackstop());
	w.add(n);
	n.drv.start(can::defaultConfig(1000000));
	w.run(30);
	for (int i = 0; i < 300; ++i) {
		CanBus::Raw r = {};
		r.id = (uint32_t)i & 0x7FF; r.dlc = 0; r.bitrate = 1000000;
		w.bus.rawQueue.push_back(r);
	}
	w.run(50);
	char m[200];
	std::snprintf(m, sizeof m, "no stall: %u received, %u lost in the chip (two buffers, 47 us a frame), every overflow event counted",
	              (unsigned)n.got.size(), (unsigned)n.chip.overflows);
	check(n.got.size() + n.chip.overflows == 300 && n.got.size() >= 150 && n.drv.stats().rxOverflows == n.chip.overflowEvents, m);
}

// ---- modes ----
static void modeTests() {
	std::printf("loopback\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		can::Config c = can::defaultConfig(500000);
		c.mode = can::Mode::Loopback;
		a.drv.start(c);
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		check(a.chip.mode() == mcp251x::kOpLoopback, "the chip is in loopback mode");
		for (uint8_t i = 0; i < 5; ++i) { a.drv.send(mk(0x300 + i, false, 4, i)); w.run(2); }
		w.run(10);
		check(a.got.size() == 5 && a.got[4].id == 0x304, "its own 5 frames come back to it");
		check(b.got.empty() && w.bus.frames == 0, "nothing went on the bus");
	}
	std::printf("listen-only\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true), l(16000000, true);
		w.add(a); w.add(b); w.add(l);
		can::Config c = can::defaultConfig(500000);
		c.mode = can::Mode::ListenOnly;
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		l.drv.start(c);
		w.run(30);
		check(l.chip.mode() == mcp251x::kOpListenOnly, "the chip is in listen-only mode");
		check(!l.drv.send(mk(0x10, false, 1, 0)), "send() is refused");
		a.drv.send(mk(0x10, false, 2, 1));
		w.run(5);
		check(l.got.size() == 1 && l.got[0].id == 0x10 && b.got.size() == 1, "it hears a frame another node acknowledges");
	}
	{
		World w;
		Node<McpBus> a(16000000, true), l(16000000, true);
		w.add(a); w.add(l);
		can::Config c = can::defaultConfig(500000);
		c.mode = can::Mode::ListenOnly;
		a.drv.start(can::defaultConfig(500000));
		l.drv.start(c);
		w.run(30);
		a.drv.send(mk(0x10, false, 2, 1));
		w.run(50);
		check(a.drv.stats().txFrames == 0 && a.chip.tec() >= 128 && a.drv.state() == can::State::ErrorPassive && l.got.empty(),
		      "alone with the sender it never acknowledges: the sender goes error-passive, and the error frames void every try");
	}
	std::printf("alone on the bus\n");
	{
		World w;
		Node<McpBus> a(16000000, true);
		w.add(a);
		a.drv.start(can::defaultConfig(500000));
		w.run(30);
		a.drv.send(mk(0x55, false, 8, 3));
		w.run(1500);
		char m[120];
		std::snprintf(m, sizeof m, "no ACK: TEC %u, error-passive, not bus-off; the driver reads TEC %u", a.chip.tec(), a.drv.txErrorCount());
		check(a.drv.state() == can::State::ErrorPassive && a.drv.txErrorCount() >= 128 && a.drv.stats().busOffs == 0, m);
		check(a.drv.txPending() == 1, "the frame is still waiting to be sent");
	}
	std::printf("frames sent in order, or not\n");
	for (int inOrder = 1; inOrder >= 0; --inOrder) {
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		can::Config c = can::defaultConfig(125000);
		c.inOrder = inOrder != 0;
		a.drv.start(c);
		b.drv.start(can::defaultConfig(125000));
		w.run(30);
		const uint32_t ids[8] = {0x700, 0x600, 0x500, 0x400, 0x300, 0x200, 0x100, 0x050};
		for (uint32_t id : ids) a.drv.send(mk(id, false, 8, 1));
		w.run(100);
		bool same = b.got.size() == 8, ordered = true;
		for (size_t i = 0; same && i < 8; ++i) if (b.got[i].id != ids[i]) ordered = false;
		std::vector<uint32_t> gotIds;
		for (auto& f : b.got) gotIds.push_back(f.id);
		std::sort(gotIds.begin(), gotIds.end());
		std::vector<uint32_t> want(ids, ids + 8);
		std::sort(want.begin(), want.end());
		if (inOrder) check(same && ordered, "inOrder: 8 frames arrive in the order sent (one TX buffer)");
		else check(gotIds == want && !ordered, "not inOrder: all 8 arrive, three buffers in use, not in the order sent");
	}
}

// ---- bus-off ----
static void busOffTests() {
	std::printf("bus-off\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		w.bus.noise = 40;   // every frame destroyed for a while: TEC climbs 8 a time
		a.drv.send(mk(0x123, false, 8, 1));
		a.drv.send(mk(0x124, false, 8, 2));
		w.run(50);
		check(a.drv.state() == can::State::BusOff && a.drv.stats().busOffs == 1, "TEC over 255: the driver says bus-off");
		check(a.chip.mode() == mcp251x::kOpConfig, "and has taken the chip off the bus (configuration mode)");
		check(a.drv.txPending() == 0 && !a.drv.send(mk(0x1, false, 0, 0)), "queued frames dropped; send() refused");
		w.run(3000);
		check(b.got.empty(), "nothing it had queued went out after the bus-off (ABAT aborted the pending buffer)");
		check(a.drv.state() == can::State::BusOff && a.chip.mode() == mcp251x::kOpConfig,
		      "3 s later still off: the chip's own recovery (128 x 11 bits) can't put it back");
		check(a.drv.start(can::defaultConfig(500000)), "start() again");
		w.run(30);
		check(a.drv.state() == can::State::ErrorActive && a.chip.tec() == 0, "back on the bus, error-active, TEC 0");
		a.drv.send(mk(0x77, false, 1, 9));
		w.run(5);
		check(!b.got.empty() && b.got.back().id == 0x77, "and its frames get through again");
	}
	std::printf("bus-off with autoRestart\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		can::Config c = can::defaultConfig(500000);
		c.autoRestart = true;
		c.busOffRestartMs = 500;
		a.drv.start(c);
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		w.bus.noise = 40;
		a.drv.send(mk(0x123, false, 8, 1));
		w.run(50);
		check(a.drv.state() == can::State::BusOff, "bus-off");
		w.run(400);
		check(a.drv.state() == can::State::BusOff, "still off before busOffRestartMs");
		w.run(150);
		check(a.drv.state() == can::State::ErrorActive && a.drv.stats().restarts == 1, "on again after 500 ms, by itself");
	}
	std::printf("a node at the wrong bit rate\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true), x(16000000, true);
		w.add(a); w.add(b); w.add(x);
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		x.drv.start(can::defaultConfig(250000));
		w.run(30);
		for (int i = 0; i < 4; ++i) a.drv.send(mk(0x200 + i, false, 8, (uint8_t)i));
		w.run(200);
		check(a.drv.stats().txFrames == 0 && w.bus.errorFrames > 0, "its error frames destroy every frame");
		check(a.drv.state() == can::State::BusOff || a.drv.state() == can::State::ErrorPassive,
		      "the sender ends error-passive or bus-off, and says so");
		check(b.drv.stats().busErrors > 0, "the other receiver counts the bus errors (MERRF)");
	}
}

// ---- faults ----
static void faultTests() {
	std::printf("no chip\n");
	for (int level = 0; level < 2; ++level) {
		World w;
		Node<McpBus> n(16000000, true);
		w.add(n);
		if (level == 0) n.chip.absent = true; else n.chip.stuck = true;
		n.drv.start(can::defaultConfig(500000));
		w.run(8);
		check(n.drv.stats().faults == 1, "seen at once: CANCTRL isn't its reset value");
		w.run(3492);
		char m[120];
		std::snprintf(m, sizeof m, "MISO reads %s: a fault, tried again every second (%u faults in 3.5 s)",
		              level == 0 ? "0xFF" : "0x00", (unsigned)n.drv.stats().faults);
		check(n.drv.state() == can::State::Fault && n.drv.stats().faults >= 3 && n.drv.stats().faults <= 4, m);
		check(!n.drv.send(mk(1, false, 0, 0)), "send() refused");
		n.chip.absent = false; n.chip.stuck = false;
		w.run(1200);
		check(n.drv.state() == can::State::ErrorActive, "plugged in: on the bus at the next try");
	}
	std::printf("the chip loses power while running\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		a.chip.powerLoss();
		w.run(1100);
		check(a.drv.stats().faults == 1, "the health check sees it is back in configuration mode: a fault");
		w.run(1100);
		check(a.drv.state() == can::State::ErrorActive && a.drv.stats().restarts == 1 && a.chip.bitrate() == 500000,
		      "configured again and back on the bus");
		a.drv.send(mk(0x42, false, 2, 1));
		w.run(5);
		check(!b.got.empty() && b.got.back().id == 0x42, "frames get through");
	}
	std::printf("configuration doesn't take, mode never reached, transfers fail\n");
	{
		World w;
		Node<McpBus> n(16000000, true);
		w.add(n);
		n.chip.ignoreCnf = true;
		n.drv.start(can::defaultConfig(500000));
		w.run(50);
		check(n.drv.state() == can::State::Fault, "CNF read back wrong: a fault, not on the bus");
		n.chip.ignoreCnf = false;
		n.chip.modeStuck = true;
		w.run(1200);
		check(n.drv.state() == can::State::Fault && n.chip.mode() == mcp251x::kOpConfig, "stuck in configuration mode: a fault after 100 ms");
		n.chip.modeStuck = false;
		w.run(1200);
		check(n.drv.state() == can::State::ErrorActive, "both cleared: on the bus");
	}
	{
		World w;
		Node<McpBus> n(16000000, true);
		w.add(n);
		n.drv.start(can::defaultConfig(500000));
		w.run(30);
		n.chip.refuse = true;
		w.run(1500);
		check(n.drv.state() == can::State::Fault, "the bus refuses every transfer: a fault");
		n.chip.refuse = false;
		w.run(1200);
		check(n.drv.state() == can::State::ErrorActive, "and recovered when it stops");
	}
	std::printf("stop() and requests\n");
	{
		World w;
		Node<McpBus> a(16000000, true), b(16000000, true);
		w.add(a); w.add(b);
		a.drv.start(can::defaultConfig(500000));
		b.drv.start(can::defaultConfig(500000));
		w.run(30);
		a.drv.stop();
		w.run(5);
		check(a.drv.state() == can::State::Stopped && a.chip.mode() == mcp251x::kOpConfig, "stop(): off the bus");
		Node<McpBus> e(8000000, true);
		check(!e.drv.start(can::defaultConfig(1000000)), "start(1 Mbit/s) with an 8 MHz crystal is refused at once");
		check(!a.drv.send(mk(0x800, false, 1, 0)) && !a.drv.send(mk(0x1, false, 9, 0)), "an 11 bit id over 0x7FF, or 9 bytes, is refused");
		a.drv.start(can::defaultConfig(500000));
		w.run(30);
		int accepted = 0;
		for (int i = 0; i < 20; ++i) if (a.drv.send(mk(0x10, false, 8, 1))) ++accepted;
		check(accepted == 8 && a.drv.txPending() == 8, "the TX queue takes 8, then send() says no");
		w.run(20);
		check(b.got.size() == 8 && a.drv.txPending() == 0, "and all 8 go");
	}
	std::printf("a DLC over 8 from another node\n");
	{
		World w;
		Node<McpBus> n(16000000, true);
		w.add(n);
		n.drv.start(can::defaultConfig(500000));
		w.run(30);
		CanBus::Raw r = {};
		r.id = 0x99; r.dlc = 15; r.bitrate = 500000;
		for (int k = 0; k < 8; ++k) r.data[k] = (uint8_t)(0xA0 + k);
		w.bus.rawQueue.push_back(r);
		w.run(5);
		check(n.got.size() == 1 && n.got[0].dlc == 8 && n.got[0].data[7] == 0xA7, "DLC 15 is read as 8 bytes (classic CAN)");
	}
}

// ---- the tick counter wraps ----
static void wrapTest() {
	std::printf("tick counter rollover\n");
	World w;
	w.now = 0xFFFFFFFFu - 1500;
	Node<McpBus> a(16000000, true), b(16000000, true);
	w.add(a); w.add(b);
	a.drv.start(can::defaultConfig(500000));
	b.drv.start(can::defaultConfig(500000));
	w.run(30);
	int sent = 0;
	for (int ms = 0; ms < 3000; ms += 100) { if (a.drv.send(mk(0x10 + ms / 100, false, 4, 1))) ++sent; w.run(100); }
	check(b.got.size() == (size_t)sent && a.drv.stats().faults == 0 && a.drv.state() == can::State::ErrorActive,
	      "frames, health checks and polls carry on across the wrap");
}

// ---- xmcp2515 ----
static void rtosTest() {
	std::printf("xmcp2515: sleeps under an OS\n");
	for (uint32_t hz : {1000u, 32768u}) {
		g_rtos = SimRtos();
		g_rtos.tickFreq = hz;
		static int me;
		g_rtos.current = &me;
		Mcp2515 chip(16000000);
		mcp2515_param_t p = mcp2515_default_param(16000000);
		p.intPin = true;
		p.pollMs = 10;
		xmcp2515<McpBus> d(p, chip);
		CanBus bus;
		bus.attach(chip);
		d.start(can::defaultConfig(500000));
		uint32_t now = 0;
		for (int i = 0; i < 400; ++i) { chip.nowUs = (uint64_t)now * 1000; d.main(now); if (i % 4 == 0) ++now; }
		const int blocks = g_rtos.blocks;
		check(d.state() == can::State::ErrorActive, hz == 1000 ? "1 kHz ticks: on the bus" : "32768 Hz ticks: on the bus");
		check(blocks > 0 && g_rtos.lastTimeout >= 1, "the thread sleeps between polls");
		const uint32_t expect = (uint32_t)(((uint64_t)10 * hz + 999) / 1000);
		char m[100];
		std::snprintf(m, sizeof m, "a 10 ms sleep is %u ticks (%u expected)", (unsigned)g_rtos.lastTimeout, (unsigned)expect);
		check(g_rtos.lastTimeout <= expect, m);
		const int sets = g_rtos.sets;
		d.onInt(now);
		check(g_rtos.sets == sets + 1, "onInt() wakes the thread");
		d.send(mk(1, false, 1, 1));
		check(g_rtos.sets == sets + 2, "send() wakes it");
	}
}

int main() {
	timingTests();
	startupTest<McpBus>("startup, mcp2515<McpBus>: bare iBlockTransport");
	startupTest<McpSpi>("startup, mcp2515<McpSpi>: itransport's SpiBlockTransport");
	exchangeTest<McpBus>("two nodes at 500 kbit/s, McpBus", 500000);
	exchangeTest<McpSpi>("two nodes at 125 kbit/s, SpiBlockTransport", 125000);
	exchangeTest<McpSpi>("two nodes at 250 kbit/s, SpiBlockTransport", 250000);
	loadTest();
	shortFramesTest();
	modeTests();
	busOffTests();
	faultTests();
	wrapTest();
	rtosTest();
	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
