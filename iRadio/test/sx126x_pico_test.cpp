// End-to-end host test for the RAK11310's radio path: sx126x over
// itransport's PicoSpiBlockTransport, over the simulated RP2040's SPI
// and DMA (itransport/test/rp2040/sim/), to a simulated SX1262
// (sim/SimSX126x.h) wired as the SPI device on the chip-select GPIO.
// The same air carries an SX1262 on a plain bus and an RFM95, and a
// MeshCore node runs over the Pico radio.
//
// g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -I../sx126x/inc -I../rfm95/inc -I../meshcore/inc -I../crypto/inc -I../third_party/monocypher -Isim -I../../isensor/inc -I../../iTransport/itransport/inc -I../../iTransport/itransport/hw/rp2040/inc -I../../iTransport/itransport/test/rp2040/sim sx126x_pico_test.cpp ../../iTransport/itransport/test/rp2040/sim/pico_sim.cpp ../../iTransport/itransport/hw/rp2040/src/PicoSpiDma.cpp ../../iTransport/itransport/hw/rp2040/src/PicoSpiBlockTransport.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SPITransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp ../meshcore/src/*.cpp monocypher.o monocypher-ed25519.o -o sx126x_pico_test
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>
#include "pico_sim.h"
#include "hardware/spi.h"
#include "PicoSpiBlockTransport.h"
#include "SimSX126x.h"
#include "SimSX1276.h"
#include "sx126x.h"
#include "rfm95.h"
#include "MeshNode.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static lora::Config cfg915(uint8_t sf = 7) {
	lora::Config c = lora::defaultConfig(915000000u);
	c.sf = sf;
	return c;
}

// The RAK11310's radio, as MeshCore sets it up: SPI1, NSS on GPIO 13,
// TCXO 1.8 V on DIO3, DIO2 as the RF switch.
static const unsigned kNss = 13;

static sx126x_param_t rakParam(sx126::iPins* pins, uint8_t sync = 0x34) {
	sx126x_param_t p = sx126x_default_param(pins);
	p.syncWord = sync;
	p.tcxo = sx126::Tcxo::V1_8;
	p.dio2RfSwitch = true;
	p.rxBoosted = true;
	return p;
}

// The SX1262 behind the simulated RP2040.
struct PicoRadio {
	sim::Sx126x chip;
	sim::Sx126xPins pins;
	sim::SpiStream wire;
	std::unique_ptr<sx126x<PicoSpiBlockTransport>> drv;
	explicit PicoRadio(sim::Air& air, uint8_t sync = 0x34) : pins(chip) {
		air.add(chip);
		wire.select = [this] { chip.select(); };
		wire.xfer = [this](uint8_t b) { return chip.xfer(b); };
		wire.deselect = [this] { chip.deselect(); };
		sim::spi[1].streams[kNss] = &wire;
		drv.reset(new sx126x<PicoSpiBlockTransport>(rakParam(&pins, sync), spi1, kNss));
	}
	~PicoRadio() { sim::spi[1].streams[kNss] = nullptr; }
};

// Another SX1262 on a plain bus, and an RFM95.
struct PlainRadio {
	sim::Sx126x chip;
	sim::Sx126xPins pins;
	std::unique_ptr<sx126x<sim::Sx126xBus>> drv;
	explicit PlainRadio(sim::Air& air) : pins(chip) {
		air.add(chip);
		drv.reset(new sx126x<sim::Sx126xBus>(rakParam(&pins), chip));
	}
};

struct World {
	sim::Air air;
	uint32_t t = 0;
	std::vector<std::function<void(uint32_t)>> parts;
	// Each ms: the air, the chips, then each driver several times with
	// the RP2040 simulation stepping between (a DMA transfer completes in
	// a step, its interrupt runs, the driver sees it land).
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++t) {
			air.tick(t);
			for (auto& p : parts) p(t);
		}
	}
};

template <typename D> static lora::Event next(D& d, uint8_t* buf = nullptr, uint8_t cap = 0) {
	lora::Event e;
	if (!d.takeEvent(&e, buf, cap)) { e.kind = lora::ev_fault; e.len = 0xEE; }
	return e;
}

static bool startUp(World& w, std::function<bool()> ready) {
	for (int i = 0; i < 300 && !ready(); ++i) w.run(1);
	return ready();
}

static void testLink() {
	sim::reset();
	World w;
	PicoRadio a(w.air);
	PlainRadio b(w.air);
	w.parts.push_back([&](uint32_t now) {
		a.chip.tick(now);
		b.chip.tick(now);
		for (int i = 0; i < 40; ++i) { a.drv->main(now); sim::step(); b.drv->main(now); }
	});
	CHECK(startUp(w, [&] { return a.drv->ready() && b.drv->ready(); }));
	CHECK(a.chip.tcxoOn && a.chip.dio2 && a.chip.syncWord() == 0x3444 && a.chip.calibrations == 1);
	CHECK(a.chip.busyViolations == 0 && a.chip.badCommands == 0 && a.chip.resets == 1);
	// Pico -> plain, 255 bytes: one WriteBuffer, header and data as two
	// DMA transfers under one chip-select.
	std::vector<uint8_t> msg(255);
	for (size_t i = 0; i < msg.size(); ++i) msg[i] = (uint8_t)(i * 7 + 1);
	CHECK(b.drv->receive(cfg915(), 0));
	w.run(10);
	CHECK(a.drv->transmit(cfg915(), msg.data(), 255));
	w.run(600);
	uint8_t buf[255];
	CHECK(next(*a.drv).kind == lora::ev_tx_done);
	lora::Event e = next(*b.drv, buf, sizeof buf);
	CHECK(e.kind == lora::ev_rx_done && e.len == 255 && std::memcmp(buf, msg.data(), 255) == 0);
	// Plain -> Pico, twice in RX continuous (ReadBuffer from where each
	// packet starts), then an RX single that times out.
	CHECK(a.drv->receive(cfg915(), 0));
	w.run(10);
	for (int k = 0; k < 2; ++k) {
		const uint8_t m[5] = {(uint8_t)k, 2, 3, 4, 5};
		CHECK(b.drv->transmit(cfg915(), m, 5));
		w.run(100);
		next(*b.drv);
		e = next(*a.drv, buf, sizeof buf);
		CHECK(e.kind == lora::ev_rx_done && e.len == 5 && buf[0] == k && e.rssiDbm == -51 && e.snrDb == 10);
	}
	CHECK(a.drv->receive(cfg915(), 8));
	w.run(40);
	CHECK(next(*a.drv).kind == lora::ev_rx_timeout);
	// Sleep and wake through the Pico transport (the wake transfer goes
	// out with BUSY high).
	CHECK(a.drv->powerDown());
	w.run(5);
	CHECK(a.chip.mode == sim::Sx126x::Sleep);
	CHECK(a.drv->transmit(cfg915(), msg.data(), 10));
	w.run(100);
	CHECK(a.chip.wakes == 1 && next(*a.drv).kind == lora::ev_tx_done);
	CHECK(a.chip.busyViolations == 0 && a.chip.badCommands == 0 && a.drv->stats().faults == 0);
	CHECK(a.chip.commands > 60);
}

// No DMA channels left: transfers refused, the driver faults and backs
// off rather than hang; with channels, it starts.
static void testNoDma() {
	sim::reset();
	sim::dmaChannelsAvailable = 0;
	World w;
	PicoRadio a(w.air);
	w.parts.push_back([&](uint32_t now) { a.chip.tick(now); for (int i = 0; i < 40; ++i) { a.drv->main(now); sim::step(); } });
	w.run(400);
	CHECK(!a.drv->ready() && a.drv->stats().faults >= 1);
}

// A MeshCore node on the Pico radio, and one on an RFM95.
static void testMeshCore() {
	using namespace meshcore;
	sim::reset();
	World w;
	PicoRadio rak(w.air, 0x12);
	sim::Sx1276 rfmChip;
	w.air.add(rfmChip);
	rfm95_param_t rp = rfm95_default_param();
	rp.syncWord = 0x12;
	rfm95<sim::Bus> rfm(rp, rfmChip);
	LocalIdentity idA, idB;
	uint8_t seed[32];
	for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(i * 3 + 1);
	while (!idA.fromSeed(seed)) ++seed[0];
	for (int i = 0; i < 32; ++i) seed[i] = (uint8_t)(i * 5 + 2);
	while (!idB.fromSeed(seed)) ++seed[0];
	NodeParam np = defaultNodeParam();
	np.randomSeed = 7;
	Node a(*rak.drv, idA, np);
	np.randomSeed = 8;
	Node b(rfm, idB, np);
	a.addChannel(kPublicChannelKey, 16);
	b.addChannel(kPublicChannelKey, 16);
	std::vector<std::string> gotA, gotB;
	w.parts.push_back([&](uint32_t now) {
		rak.chip.tick(now);
		rfmChip.tick(now);
		for (int i = 0; i < 40; ++i) { a.main(now); sim::step(); b.main(now); }
		NodeEvent e;
		uint8_t buf[200];
		while (a.takeEvent(&e, buf, sizeof buf)) if (e.kind == node_ev_group_text) gotA.push_back((const char*)buf);
		while (b.takeEvent(&e, buf, sizeof buf)) if (e.kind == node_ev_group_text) gotB.push_back((const char*)buf);
	});
	w.run(300);
	a.begin(w.t);
	b.begin(w.t);
	w.run(50);
	CHECK(a.sendGroupText(0, 1700000000u, "rak11310", "hello over the RP2040"));
	for (int i = 0; i < 3000 && gotB.empty(); ++i) w.run(1);
	CHECK(gotB.size() == 1 && gotB[0] == "rak11310: hello over the RP2040");
	CHECK(b.sendGroupText(0, 1700000001u, "rfm", "and back"));
	for (int i = 0; i < 3000 && gotA.empty(); ++i) w.run(1);
	CHECK(gotA.size() == 1 && gotA[0] == "rfm: and back");
	CHECK(rak.chip.busyViolations == 0 && rak.drv->stats().faults == 0);
}

int main() {
	testLink();
	testNoDma();
	testMeshCore();
	std::printf("sx126x_pico_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
