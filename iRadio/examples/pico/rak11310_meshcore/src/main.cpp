/*
 * A MeshCore node on a RAK11310 (RP2040 + SX1262), Pico SDK, no RTOS.
 *
 * It listens on MeshCore's Public channel with the US preset (910.525 MHz,
 * SF7, 62.5 kHz, CR 4/5), sends one flood advert named "RAK11310" once
 * the radio is listening, and prints the group texts and adverts it hears
 * on UART0 (115200).
 *
 *   radio:  sx126x<PicoSpiBlockTransport> on SPI1 (SCK 10, MOSI 11,
 *           MISO 12), NSS 13, NRESET 14, BUSY 15, DIO1 29
 *   mesh:   meshcore::Node, run from the main loop, which sleeps (WFE)
 *           as long as Node::sleepHintMs() allows; the DMA and DIO1
 *           interrupts end the sleep
 *
 * The pins and radio settings are MeshCore's for this board
 * (variants/rak11310, which takes them from RAK's SX126x-Arduino): TCXO
 * at 1.8 V on DIO3, RF switch on DIO2, 140 mA, RX boosted gain, up to 22
 * dBm. Not checked against RAK's schematic.
 *
 * The identity is made new at every start from the RP2040's random
 * source (pico_rand): a real node keeps it in flash so its contacts know
 * it again. There is no clock: adverts and messages carry seconds since
 * start.
 *
 * Built with the Pico SDK 2.1.1 for the RP2040 (PICO_BOARD=pico); not run
 * on a board.
 */

#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/rand.h"
#include "hardware/gpio.h"
#include "hardware/spi.h"
#include "hardware/sync.h"

#include "PicoSpiBlockTransport.h"
#include "sx126x.h"
#include "MeshNode.h"

static const unsigned kSck = 10, kMosi = 11, kMiso = 12;
static const unsigned kNss = 13, kReset = 14, kBusy = 15, kDio1 = 29;

// BUSY, NRESET on GPIOs. NRESET is driven low to reset and left as an
// input (the chip pulls it up) otherwise, as it is open drain on the chip.
struct RakPins : sx126::iPins {
	bool busy() const override { return gpio_get(kBusy); }
	bool canReset() const override { return true; }
	void reset(bool on) override {
		if (on) { gpio_put(kReset, false); gpio_set_dir(kReset, GPIO_OUT); }
		else gpio_set_dir(kReset, GPIO_IN);
	}
};
static RakPins pins;

static sx126x_param_t radioParam() {
	sx126x_param_t p = sx126x_default_param(&pins);
	p.syncWord = 0x12;                 // MeshCore's (0x1424 on the SX1262)
	p.tcxo = sx126::Tcxo::V1_8;
	p.tcxoStartMs = 5;
	p.dio2RfSwitch = true;
	p.dcdc = true;
	p.rxBoosted = true;
	p.currentLimitMa = 140;
	p.maxPowerDbm = 22;
	p.dio1Interrupt = true;
	return p;
}

static uint32_t nowMs() { return to_ms_since_boot(get_absolute_time()); }

// After the parameters: the transport's (spi, chip-select, bus mutex, DMA line).
static sx126x<PicoSpiBlockTransport> radio(radioParam(), spi1, kNss);
static meshcore::LocalIdentity identity;
static meshcore::Node node(radio, identity, meshcore::defaultNodeParam());

// DIO1's rising edge: stamp the radio's event (the interrupt also ends
// the main loop's WFE).
static void onDio1() {
	if (gpio_get_irq_event_mask(kDio1) & GPIO_IRQ_EDGE_RISE) {
		gpio_acknowledge_irq(kDio1, GPIO_IRQ_EDGE_RISE);
		radio.onDio1(nowMs());
	}
}

static void printEvent(const meshcore::NodeEvent& e, const uint8_t* buf) {
	switch (e.kind) {
	case meshcore::node_ev_group_text:
		printf("[ch %u, %d dBm, %d dB, %u hops] %s\n", e.channel, e.rssiDbm, e.snrDb, e.hops, (const char*)buf);
		break;
	case meshcore::node_ev_advert:
		printf("advert: %s (%d dBm, %u hops)\n", e.advertDataValid ? e.advert.name : "?", e.rssiDbm, e.hops);
		break;
	case meshcore::node_ev_sent:
		printf("sent (type %u)\n", (unsigned)e.type);
		break;
	case meshcore::node_ev_fault:
		printf("radio fault: it starts again\n");
		break;
	default:
		break;
	}
}

int main() {
	stdio_init_all();
	printf("MeshCore node on the RAK11310\n");

	spi_init(spi1, 8 * 1000 * 1000);
	spi_set_format(spi1, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
	gpio_set_function(kSck, GPIO_FUNC_SPI);
	gpio_set_function(kMosi, GPIO_FUNC_SPI);
	gpio_set_function(kMiso, GPIO_FUNC_SPI);
	gpio_init(kBusy);
	gpio_set_dir(kBusy, GPIO_IN);
	gpio_init(kReset);
	gpio_set_dir(kReset, GPIO_IN);
	gpio_init(kDio1);
	gpio_set_dir(kDio1, GPIO_IN);
	gpio_add_raw_irq_handler(kDio1, onDio1);
	gpio_set_irq_enabled(kDio1, GPIO_IRQ_EDGE_RISE, true);
	irq_set_enabled(IO_IRQ_BANK0, true);

	uint8_t seed[32];
	for (int i = 0; i < 32; i += 4) {
		const uint32_t r = get_rand_32();
		memcpy(seed + i, &r, 4);
	}
	while (!identity.fromSeed(seed)) ++seed[0];   // public keys starting 00/FF are refused
	memset(seed, 0, sizeof seed);

	node.addChannel(meshcore::kPublicChannelKey, 16);
	node.begin(nowMs());

	bool advertised = false;
	for (;;) {
		node.main(nowMs());
		if (!advertised && radio.receivingContinuous()) {   // started and listening
			meshcore::AdvertData ad = meshcore::AdvertData();
			ad.type = meshcore::adv_chat;
			strcpy(ad.name, "RAK11310");
			advertised = node.sendAdvert(nowMs() / 1000u, ad, true);
		}
		meshcore::NodeEvent e;
		uint8_t buf[185];
		while (node.takeEvent(&e, buf, sizeof buf)) printEvent(e, buf);
		// Sleep until an interrupt or the node's next deadline.
		const uint32_t ms = node.sleepHintMs(nowMs());
		if (ms > 1) best_effort_wfe_or_timeout(make_timeout_time_ms(ms));
	}
}
