/*
 * Stm32EsWifiSpiBus_test.cpp
 *
 * Host test for hw/stm32's Stm32EsWifiSpiBus: the real source and
 * itransport's real Stm32SpiItCallbacks.cpp and BusTransport.cpp, over a
 * stand-in HAL (stub_hal/main.h) whose SPI and GPIO calls go to a
 * simulated wire: 16-bit words, chip-select, RSTN, WAKEUP and READY. The
 * wire either plays scripted answers (the bus on its own) or carries the
 * words to the simulated module (test/sim/SimIsm43362.h), with
 * eswifi::Ism43362 driving the bus as it will on the board.
 *
 * The HAL's behaviour assumed: a _IT call starts the transfer and returns
 * HAL_OK (or HAL_BUSY when it can't), the completion callback comes later
 * from the interrupt, with the peripheral ready again, so the callback may
 * start the next transfer (ST's SPI_CloseRxTx_ISR sets the state READY
 * before calling it). HAL_SPI_Abort ends a transfer without a callback.
 *
 *   g++ -std=c++17 -Wall -Wextra -Istub_hal -I../inc -I../../inc -I../../hw/stm32/inc \
 *       -I../../test/sim -I../../../iTransport/itransport/inc Stm32EsWifiSpiBus_test.cpp \
 *       ../../hw/stm32/src/Stm32EsWifiSpiBus.cpp ../src/Ism43362.cpp \
 *       ../../../iTransport/itransport/src/BusTransport.cpp \
 *       ../../../iTransport/itransport/hw/stm32/src/Stm32SpiItCallbacks.cpp -o Stm32EsWifiSpiBus_test
 */

#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>
#include "main.h"
#include "Stm32EsWifiSpiBus.h"
#include "Ism43362.h"
#include "SimIsm43362.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

FakeDwt g_dwt = {};
FakeCoreDebug g_coreDebug = {};
uint32_t SystemCoreClock = 80000000;

static GPIO_TypeDef PORTB = {1}, PORTE = {4};
static SPI_HandleTypeDef hspi3 = {3};
static const uint16_t kCs = 1u << 0, kReady = 1u << 1, kRst = 1u << 8, kWake = 1u << 13;

static Stm32EsWifiPins boardPins(bool wakeHigh = false) {
	Stm32EsWifiPins p;
	p.csPort = &PORTE; p.csPin = kCs;
	p.rstPort = &PORTE; p.rstPin = kRst;
	p.wakePort = &PORTB; p.wakePin = kWake;
	p.readyPort = &PORTE; p.readyPin = kReady;
	p.wakeHigh = wakeHigh;
	return p;
}

// ---------------------------------------------------------------------------
// The wire: what the module's side of the pins and the SPI sees.
struct Wire {
	// The module: a simulated one, or (nullptr) a script.
	SimIsm43362* sim = nullptr;
	Stm32EsWifiSpiBus* bus = nullptr;     // for READY's interrupt
	uint32_t now = 0;
	uint32_t simRises = 0;

	// Scripted mode: READY's level outside a read, and the next answer.
	bool readyLevel = false;
	std::vector<uint8_t> script;
	bool stuffScript = false;         // READY stays high through each read

	// Pins as driven.
	bool csLow = false, rstLow = false, wakeHigh = false;
	bool wakeDriven = false;
	int csFalls = 0;

	// The window in progress.
	bool inWrite = false, inRead = false;
	std::vector<uint8_t> wbuf, out;
	size_t pos = 0;
	bool stuck = false;               // READY stays high in this read
	std::vector<std::vector<uint8_t>> writes;   // each write window's bytes

	// The SPI.
	enum class Pend { None, Tx, TxRx } pend = Pend::None;
	uint8_t* rxDst = nullptr;
	bool holdIrq = false;             // the interrupt never comes
	int halBusy = 0;                  // the next n starts are refused
	bool mosiNonZero = false;         // a read sent anything but 0x0000
	bool startCsHigh = false;         // a transfer started with chip-select high
	bool startDuringPend = false;
	uint32_t csLowAt = 0;             // cycles when chip-select fell
	uint32_t minSetup = 0xFFFFFFFF;   // fewest cycles from chip-select low to a window's first transfer
	bool firstOfWindow = false;
	int aborts = 0, words = 0;

	bool ready() const {
		if (inRead) return pos < out.size() || stuck;
		return sim ? sim->esReady() : readyLevel;
	}
	void tickSim() {
		if (!sim) return;
		sim->tick(now);
		while (simRises != sim->esReadyRises()) {
			++simRises;
			if (bus) bus->onReadyRiseFromIsr();
		}
	}
	void csEdge(bool low) {
		if (low == csLow) return;
		csLow = low;
		if (low) {
			++csFalls;
			csLowAt = g_dwt.CYCCNT.v;
			firstOfWindow = true;
			return;
		}
		if (inWrite) {
			writes.push_back(wbuf);
			if (sim) {
				sim->esBeginWrite(wbuf.data(), static_cast<uint16_t>(wbuf.size()));
				tickSim();
			}
		}
		inWrite = inRead = false;
		wbuf.clear();
	}
	bool startCheck() {
		if (pend != Pend::None) startDuringPend = true;
		if (!csLow) startCsHigh = true;
		if (firstOfWindow) {
			firstOfWindow = false;
			const uint32_t d = g_dwt.CYCCNT.v - csLowAt;
			if (d < minSetup) minSetup = d;
		}
		if (halBusy > 0) { --halBusy; return false; }
		return true;
	}
	HAL_StatusTypeDef transmit(uint8_t* p, uint16_t n) {
		if (!startCheck()) return HAL_BUSY;
		inWrite = true;
		wbuf.insert(wbuf.end(), p, p + 2u * n);
		pend = Pend::Tx;
		return HAL_OK;
	}
	HAL_StatusTypeDef transmitReceive(uint8_t* tx, uint8_t* rx, uint16_t n) {
		if (!startCheck()) return HAL_BUSY;
		if (n != 1) return HAL_ERROR;   // the bus reads a word at a time
		if (tx[0] != 0 || tx[1] != 0) mosiNonZero = true;
		if (!inRead) {
			inRead = true;
			pos = 0;
			out.clear();
			stuck = false;
			if (sim) {
				static uint8_t big[8192];
				sim->esBeginRead(big, sizeof big);
				tickSim();
				if (sim->esFailed()) stuck = true;
				else out.assign(big, big + sim->esReadLength());
			} else {
				out = script;
				stuck = stuffScript;
			}
		}
		rxDst = rx;
		pend = Pend::TxRx;
		return HAL_OK;
	}
	// The interrupts that are due, in order (each may start the next word).
	void deliver() {
		for (int i = 0; i < 100000 && pend != Pend::None && !holdIrq; ++i) {
			const Pend p = pend;
			pend = Pend::None;
			if (p == Pend::Tx) {
				HAL_SPI_TxCpltCallback(&hspi3);
			} else {
				if (pos + 1 < out.size()) { rxDst[0] = out[pos]; rxDst[1] = out[pos + 1]; }
				else { rxDst[0] = rxDst[1] = 0x15; }
				pos += 2;
				++words;
				HAL_SPI_TxRxCpltCallback(&hspi3);
			}
		}
	}
};
static Wire g_wire;

void HAL_GPIO_WritePin(GPIO_TypeDef* port, uint16_t pin, GPIO_PinState s) {
	if (port == &PORTE && pin == kCs) g_wire.csEdge(s == GPIO_PIN_RESET);
	else if (port == &PORTE && pin == kRst) {
		g_wire.rstLow = s == GPIO_PIN_RESET;
		if (g_wire.sim) g_wire.sim->esReset(g_wire.rstLow);
	} else if (port == &PORTB && pin == kWake) {
		g_wire.wakeHigh = s == GPIO_PIN_SET;
		g_wire.wakeDriven = true;
	}
}
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef* port, uint16_t pin) {
	if (port == &PORTE && pin == kReady) return g_wire.ready() ? GPIO_PIN_SET : GPIO_PIN_RESET;
	return GPIO_PIN_RESET;
}
HAL_StatusTypeDef HAL_SPI_Transmit_IT(SPI_HandleTypeDef*, uint8_t* p, uint16_t n) { return g_wire.transmit(p, n); }
HAL_StatusTypeDef HAL_SPI_TransmitReceive_IT(SPI_HandleTypeDef*, uint8_t* tx, uint8_t* rx, uint16_t n) {
	return g_wire.transmitReceive(tx, rx, n);
}
HAL_StatusTypeDef HAL_SPI_Abort(SPI_HandleTypeDef*) {
	++g_wire.aborts;
	g_wire.pend = Wire::Pend::None;
	return HAL_OK;
}

static int g_wakes = 0;
static void onWake(void*) { ++g_wakes; }

static void resetWire() {
	g_wire = Wire();
	g_wakes = 0;
}

static std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

// ---------------------------------------------------------------------------
// The bus on its own, against scripts.
static void testBusAlone() {
	std::printf("bus alone\n");
	resetWire();
	Stm32EsWifiSpiBus bus(&hspi3, boardPins());
	g_wire.bus = &bus;
	bus.esSetWake(onWake, nullptr);
	bus.begin();
	check((g_coreDebug.DEMCR & CoreDebug_DEMCR_TRCENA_Msk) && (g_dwt.CTRL & DWT_CTRL_CYCCNTENA_Msk), "begin() starts the cycle counter");
	check(!g_wire.csLow && g_wire.wakeDriven && !g_wire.wakeHigh, "begin(): chip-select high, WAKEUP low (ST's level)");

	// Reset: RSTN low, then high; WAKEUP to its level again.
	bus.esReset(true);
	check(g_wire.rstLow, "esReset(true): RSTN low");
	g_wire.wakeDriven = false;
	bus.esReset(false);
	check(!g_wire.rstLow && g_wire.wakeDriven && !g_wire.wakeHigh, "esReset(false): RSTN high, WAKEUP driven to its level");
	check(g_wire.aborts == 0, "no abort when nothing is in flight");

	// READY's rises are counted and wake the driver.
	bus.onReadyRiseFromIsr();
	bus.onReadyRiseFromIsr();
	check(bus.esReadyRises() == 2 && g_wakes == 2, "READY's rises counted, each wakes");

	// A write: one transfer of len/2 words after the 15 us set-up.
	g_wire.readyLevel = true;
	g_wakes = 0;
	const std::vector<uint8_t> cmd = bytes("C?\r\n");
	check(!bus.esBeginWrite(cmd.data(), 3), "an odd-length write is refused");
	check(!bus.esBusy() && !g_wire.csLow, "and nothing started");
	check(bus.esBeginWrite(cmd.data(), 4), "a write starts");
	check(g_wire.csLow && bus.esBusy(), "chip-select low, busy until the interrupt");
	check(g_wire.minSetup >= 15u * 80u, "15 us (1200 cycles at 80 MHz) between chip-select low and the first word");
	check(!bus.esBeginWrite(cmd.data(), 4), "a second transfer while one is in flight is refused");
	check(bus.esBusy(), "esBusy() only looks: still busy, nothing waited");
	g_wire.deliver();
	check(g_wakes == 1, "the completion wakes the driver");
	check(!bus.esBusy() && !bus.esFailed(), "landed, not failed");
	check(!g_wire.csLow, "chip-select high once landed");
	check(g_wire.writes.size() == 1 && g_wire.writes[0] == cmd, "the four bytes went out in one window");

	// A read: words while READY stays high, 0x0000 sent.
	g_wire.script = bytes("\r\nOK\r\n> ");
	uint8_t buf[64];
	std::memset(buf, 0xEE, sizeof buf);
	g_wire.words = 0;
	check(bus.esBeginRead(buf, sizeof buf), "a read starts");
	g_wire.deliver();
	check(!bus.esBusy() && !bus.esFailed(), "the read landed");
	check(bus.esReadLength() == 8 && std::memcmp(buf, "\r\nOK\r\n> ", 8) == 0, "8 bytes, in memory order");
	check(!bus.esReadTruncated() && g_wire.words == 4, "four words, READY low after the last, not truncated");
	check(!g_wire.mosiNonZero, "0x0000 sent while reading");
	check(!g_wire.startCsHigh && !g_wire.startDuringPend, "every word inside the window, one at a time");
	check(!g_wire.csLow, "chip-select high after the read");

	// An answer longer than the buffer: what fits, the rest drained.
	g_wire.script = bytes("0123456789");
	std::memset(buf, 0xEE, sizeof buf);
	g_wire.words = 0;
	check(bus.esBeginRead(buf, 5), "a read into 5 bytes (4 usable)");
	g_wire.deliver();
	check(!bus.esBusy() && !bus.esFailed(), "landed, not failed");
	check(bus.esReadLength() == 4 && std::memcmp(buf, "0123", 4) == 0 && buf[4] == 0xEE, "4 bytes kept, nothing past them written");
	check(bus.esReadTruncated() && g_wire.words == 5, "truncated: the other 3 words clocked out and dropped");

	// A read ending at the buffer's end exactly isn't truncated.
	g_wire.script = bytes("0123");
	check(bus.esBeginRead(buf, 4), "a read of exactly the buffer");
	g_wire.deliver();
	check(!bus.esBusy() && bus.esReadLength() == 4 && !bus.esReadTruncated() && !bus.esFailed(), "full, not truncated");

	// READY low when the window opens: an empty read, over at once.
	g_wire.readyLevel = false;
	g_wakes = 0;
	g_wire.words = 0;
	check(bus.esBeginRead(buf, sizeof buf), "a read with READY low starts");
	check(!bus.esBusy() && bus.esReadLength() == 0 && !bus.esFailed() && g_wire.words == 0, "empty: no words, landed");
	check(g_wakes == 1 && !g_wire.csLow, "woken, chip-select high");

	// The module stuffing for ever: READY never falls.
	g_wire.readyLevel = true;
	g_wire.script = bytes("xx");
	g_wire.stuffScript = true;
	g_wire.words = 0;
	check(bus.esBeginRead(buf, 8), "a read with READY held high");
	g_wire.deliver();
	check(!bus.esBusy() && bus.esFailed(), "failed, not busy for ever");
	check(g_wire.words == 4 + Stm32EsWifiSpiBus::kDrainWords, "after the buffer's 4 words and kDrainWords dropped");
	check(!g_wire.csLow, "chip-select high");
	g_wire.stuffScript = false;

	// The HAL refuses to start.
	g_wire.halBusy = 1;
	check(!bus.esBeginWrite(cmd.data(), 4), "HAL_BUSY: the write isn't started");
	check(!bus.esBusy() && !g_wire.csLow, "the bus free, chip-select high");
	check(bus.esBeginWrite(cmd.data(), 4), "the next write starts");
	g_wire.deliver();
	check(!bus.esBusy() && !bus.esFailed(), "and lands");
	g_wire.halBusy = 1;
	check(!bus.esBeginRead(buf, 8), "HAL_BUSY: the read isn't started");
	check(!bus.esBusy() && !g_wire.csLow, "the bus free, chip-select high");
	g_wire.script = bytes("\r\n> ");
	check(bus.esBeginRead(buf, 8), "the next read starts");
	g_wire.deliver();
	check(!bus.esBusy() && bus.esReadLength() == 4, "and lands");
	// HAL_BUSY on a later word fails the read.
	g_wire.script = bytes("abcdefgh");
	check(bus.esBeginRead(buf, 8), "a read whose second word is refused");
	g_wire.halBusy = 1;
	g_wire.deliver();
	check(!bus.esBusy() && bus.esFailed() && !g_wire.csLow, "failed, landed, chip-select high");

	// No interrupt: busy for as long as it takes, never waiting; the
	// driver's reset aborts it.
	g_wire.holdIrq = true;
	check(bus.esBeginWrite(cmd.data(), 4), "a write whose interrupt never comes");
	g_wire.deliver();
	for (int i = 0; i < 1000; ++i) (void)bus.esBusy();
	check(bus.esBusy(), "still busy after 1000 looks (none of them waited)");
	bus.esReset(true);
	check(g_wire.aborts == 1 && bus.aborts() == 1, "esReset(true) aborts it");
	check(!bus.esBusy() && bus.esFailed() && !g_wire.csLow && g_wire.rstLow, "landed failed, chip-select high, RSTN low");
	g_wire.holdIrq = false;
	bus.esReset(false);
	check(bus.esBeginWrite(cmd.data(), 4), "the bus works again");
	g_wire.deliver();
	check(!bus.esBusy() && !bus.esFailed(), "and lands");

	// Zephyr's WAKEUP level.
	resetWire();
	Stm32EsWifiSpiBus z(&hspi3, boardPins(true));
	z.begin();
	check(g_wire.wakeHigh, "wakeHigh: WAKEUP high (Zephyr's level)");
	z.esReset(true);
	z.esReset(false);
	check(g_wire.wakeHigh, "and again after a reset");
}

// ---------------------------------------------------------------------------
// The driver over the bus over the wire to the simulated module.
struct Host : iNetDeviceHost {
	std::deque<uint8_t> rx[4], tx[4];
	std::vector<std::pair<int, SocketEvent>> events;
	std::vector<DeviceEvent> dev;
	int wakes = 0;
	bool resolvedOk = false;
	IpAddress resolvedIp;
	size_t rxSpace(uint8_t s) override { return 4096 - rx[s].size(); }
	void rxDeliver(uint8_t s, const uint8_t* d, size_t n) override { rx[s].insert(rx[s].end(), d, d + n); }
	size_t txPending(uint8_t s) override { return tx[s].size(); }
	size_t txTake(uint8_t s, uint8_t* d, size_t max) override {
		size_t n = 0;
		while (n < max && !tx[s].empty()) { d[n++] = tx[s].front(); tx[s].pop_front(); }
		return n;
	}
	void socketEvent(uint8_t s, SocketEvent e) override { events.push_back({s, e}); }
	void deviceEvent(DeviceEvent e) override { dev.push_back(e); }
	void addressChanged(const NetConfig&) override {}
	void resolved(bool ok, const IpAddress& ip) override { resolvedOk = ok; resolvedIp = ip; }
	void timeReceived(bool, uint64_t, uint32_t) override {}
	void wakeFromIsr() override { ++wakes; }
	bool has(int s, SocketEvent e) const {
		for (auto& p : events) if (p.first == s && p.second == e) return true;
		return false;
	}
	int countDev(DeviceEvent e) const {
		int n = 0;
		for (auto d : dev) if (d == e) ++n;
		return n;
	}
};

static const IpAddress kEcho(10, 0, 0, 7);

struct Rig {
	SimIsm43362 sim;
	Host host;
	std::unique_ptr<Stm32EsWifiSpiBus> bus;
	std::unique_ptr<eswifi::Ism43362> chip;
	uint32_t now = 1000;
	int spins = 0;

	Rig() {
		resetWire();
		bus.reset(new Stm32EsWifiSpiBus(&hspi3, boardPins()));
		g_wire.sim = &sim;
		g_wire.bus = bus.get();
		bus->begin();
		chip.reset(new eswifi::Ism43362(eswifi::Param(), *bus));
		chip->attach(host);
		sim.aps.push_back({"home", "correct horse", true});
		sim.dnsTable["example.com"] = IpAddress(93, 184, 216, 34);
		sim.servers.push_back({kEcho, 7, true, {}});
	}
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++now) {
			g_wire.now = now;
			g_wire.tickSim();
			g_wire.deliver();
			int j = 0;
			for (; j < 400; ++j) {
				const uint32_t r = chip->poll(now);
				g_wire.deliver();
				if (r != 0) break;
			}
			if (j == 400) ++spins;
		}
	}
	template <typename F>
	bool runUntil(uint32_t ms, F cond) {
		for (uint32_t i = 0; i < ms; ++i) {
			if (cond()) return true;
			run(1);
		}
		return cond();
	}
	bool clean() {
		for (auto& m : sim.misuseWhat) std::printf("    misuse: %s\n", m.c_str());
		return sim.misuse == 0 && spins == 0 && !g_wire.mosiNonZero && !g_wire.startCsHigh && !g_wire.startDuringPend;
	}
};

static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
	std::vector<uint8_t> v(n);
	for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 7 + (i >> 8));
	return v;
}

static void testDriverOverBus() {
	std::printf("driver over the bus\n");
	Rig r;
	NetConfig cfg;
	cfg.dhcp = true;
	r.chip->configure(cfg);
	check(r.runUntil(3000, [&] { return r.host.countDev(DeviceEvent::Ready) > 0; }), "the module started (reset, prompt, I?, Z5)");
	check(r.sim.resets == 1, "one reset");
	check(std::strlen(r.chip->firmware()) > 0, "firmware read");
	r.chip->join("home", "correct horse");
	check(r.runUntil(5000, [&] { return r.host.countDev(DeviceEvent::LinkUp) > 0; }), "joined");
	check(r.chip->address().ip.b[0] != 0, "an address from C0");

	r.chip->resolve("example.com");
	check(r.runUntil(2000, [&] { return r.host.resolvedOk; }) && r.host.resolvedIp == IpAddress(93, 184, 216, 34), "D0 resolved");

	check(r.chip->connect(0, kEcho, 7, 0), "connect to the echo server");
	check(r.runUntil(3000, [&] { return r.host.has(0, SocketEvent::Connected); }), "connected");
	const std::vector<uint8_t> sent = pattern(3000, 5);
	r.host.tx[0].insert(r.host.tx[0].end(), sent.begin(), sent.end());
	std::vector<uint8_t> got;
	for (int i = 0; i < 10000 && got.size() < sent.size(); ++i) {
		r.run(1);
		got.insert(got.end(), r.host.rx[0].begin(), r.host.rx[0].end());
		r.host.rx[0].clear();
	}
	check(got == sent, "3000 bytes echoed whole (S3 in 1200 byte pieces, R0 up to 1460)");

	check(r.chip->listen(1, 8080), "listen on 8080");
	r.run(500);
	check(r.sim.listening(1), "the module listens");
	check(r.sim.remoteConnect(8080, IpAddress(10, 0, 0, 99), 40000) == 1, "a client connects");
	check(r.runUntil(3000, [&] { return r.host.has(1, SocketEvent::Connected); }), "accepted");
	r.sim.remoteSend(1, bytes("hello"));
	check(r.runUntil(2000, [&] { return r.host.rx[1].size() == 5; }), "its 5 bytes delivered");
	check(r.clean(), "no misuse of the module, no spinning, 0x0000 on reads, one word at a time");

	// The module stuffing for ever: the read fails, the driver resets it.
	const int resets = r.sim.resets;
	r.sim.stuffForever = true;
	r.run(3000);
	r.sim.stuffForever = false;
	check(r.sim.resets > resets, "a read that never ends: the driver resets the module");
	check(r.runUntil(15000, [&] { return r.host.countDev(DeviceEvent::LinkUp) >= 2; }), "and joins again by itself");
	check(r.clean(), "still no misuse");

	// An interrupt that never comes: the driver's timeout, the bus aborted.
	g_wire.holdIrq = true;
	const int resets2 = r.sim.resets;
	r.run(4000);
	g_wire.holdIrq = false;
	check(r.bus->aborts() >= 1, "the stuck transfer was aborted by the reset");
	check(r.sim.resets > resets2, "the module reset");
	check(r.runUntil(15000, [&] { return r.host.countDev(DeviceEvent::LinkUp) >= 3; }), "and joined again");
	check(r.clean(), "still no misuse");
}

int main() {
	testBusAlone();
	testDriverOverBus();
	std::printf("\n%s: %d failure(s)\n", g_failures ? "FAILED" : "passed", g_failures);
	return g_failures ? 1 : 0;
}
