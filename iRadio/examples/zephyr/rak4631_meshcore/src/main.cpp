/*
 * A MeshCore node on a RAK4631 (nRF52840 + SX1262) under Zephyr.
 *
 * It listens on MeshCore's Public channel with the US preset (910.525 MHz,
 * SF7, 62.5 kHz, CR 4/5), sends one flood advert named "RAK4631" at start,
 * and prints the group texts and adverts it hears on the console.
 *
 *   radio:  sx126x<ZephyrSpiBlockTransport>, the SX1262 on SPI1 (the
 *           board's `lora` devicetree node), BUSY, NRESET and DIO1 through
 *           ZephyrSx126xPins, P1.05 driven high (the board overlay)
 *   mesh:   meshcore::Node in its own CMSIS-RTOS2 thread (xMeshNode),
 *           woken by DIO1 and by each finished SPI transfer
 *
 * The SX1262 settings are MeshCore's for this board (variants/rak4631):
 * TCXO at 1.8 V on DIO3, RF switch on DIO2, 140 mA, RX boosted gain, up
 * to 22 dBm. Zephyr's devicetree for the board gives the TCXO 3.3 V; 1.8
 * V is what MeshCore and Meshtastic, running on these boards, use. If the
 * radio fails to start with "dev-err 0x20" (the oscillator didn't start),
 * try V3_3.
 *
 * The identity (the Ed25519 key) is made new at every start from the
 * nRF52840's random number generator: a real node keeps it (Zephyr's
 * settings subsystem, or a flash page) so its contacts know it again.
 * There is no clock either: adverts and messages carry seconds since
 * start until something sets the time (GNSS, SNTP, a phone).
 *
 * Built against Zephyr v4.4.2 for rak4631/nrf52840 with the GNU Arm
 * toolchain (xPack 13.3); not run on a board.
 */

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/entropy.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/spi.h>
#include <zephyr/sys/printk.h>
#include <string.h>

#include "cmsis_os2.h"
#include "ZephyrSpiBlockTransport.h"
#include "ZephyrSx126xPins.h"
#include "sx126x.h"
#include "MeshNode.h"
#include "xMeshNode.h"

#define LORA_NODE DT_NODELABEL(lora)
#define USER_NODE DT_PATH(zephyr_user)

static const struct spi_dt_spec loraSpi = SPI_DT_SPEC_GET(LORA_NODE, SPI_WORD_SET(8) | SPI_TRANSFER_MSB);
static const struct gpio_dt_spec busyPin = GPIO_DT_SPEC_GET(LORA_NODE, busy_gpios);
static const struct gpio_dt_spec resetPin = GPIO_DT_SPEC_GET(LORA_NODE, reset_gpios);
static const struct gpio_dt_spec dio1Pin = GPIO_DT_SPEC_GET(LORA_NODE, dio1_gpios);
static const struct gpio_dt_spec powerPin = GPIO_DT_SPEC_GET(USER_NODE, lora_power_gpios);

static ZephyrSx126xPins pins(&busyPin, &resetPin, &dio1Pin, &powerPin);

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

// The SPI interrupt, at the end of each transfer: the thread may be
// waiting for it.
static void onSpiDone(void*);

// The plain driver, not xsx126x: xMeshNode does the sleeping, as long as
// the node and the radio allow (Node::sleepHintMs() asks radio.busy()).
// After the parameters: the transport's (spec, bus lock, onDone, ctx).
static sx126x<ZephyrSpiBlockTransport> radio(radioParam(), &loraSpi, nullptr, onSpiDone, nullptr);
static meshcore::LocalIdentity identity;
static meshcore::Node node(radio, identity, meshcore::defaultNodeParam());
static meshcore::xMeshNode loop(node);

static void onSpiDone(void*) { loop.wakeFromIsr(); }

// DIO1's interrupt: stamp the radio's event and wake the thread.
static void onDio1(void*) {
	radio.onDio1(k_uptime_get_32());
	loop.wakeFromIsr();
}

static uint32_t secondsNow() { return k_uptime_get_32() / 1000u; }

static void printEvent(const meshcore::NodeEvent& e, const uint8_t* buf) {
	switch (e.kind) {
	case meshcore::node_ev_group_text:
		printk("[ch %u, %d dBm, %d dB, %u hops] %s\n", e.channel, e.rssiDbm, e.snrDb, e.hops, (const char*)buf);
		break;
	case meshcore::node_ev_advert:
		printk("advert: %s (%d dBm, %u hops)\n", e.advertDataValid ? e.advert.name : "?", e.rssiDbm, e.hops);
		break;
	case meshcore::node_ev_sent:
		printk("sent (type %u)\n", (unsigned)e.type);
		break;
	case meshcore::node_ev_fault:
		printk("radio fault: it starts again\n");
		break;
	default:
		break;
	}
}

K_THREAD_STACK_DEFINE(meshStack, 4096);

static void meshThread(void*) {
	if (pins.begin(onDio1, nullptr) != 0) {
		printk("SX1262 pins: not ready\n");
		return;
	}

	uint8_t seed[32];
	const struct device* rng = DEVICE_DT_GET(DT_CHOSEN(zephyr_entropy));
	if (!device_is_ready(rng) || entropy_get_entropy(rng, seed, sizeof seed) != 0) {
		printk("no random number generator\n");
		return;
	}
	while (!identity.fromSeed(seed)) ++seed[0];   // public keys starting 00/FF are refused
	memset(seed, 0, sizeof seed);

	node.addChannel(meshcore::kPublicChannelKey, 16);
	node.begin(k_uptime_get_32());

	bool advertised = false;
	for (;;) {
		loop.step(k_uptime_get_32());
		if (!advertised && radio.receivingContinuous()) {   // started and listening
			meshcore::AdvertData ad = meshcore::AdvertData();
			ad.type = meshcore::adv_chat;
			strcpy(ad.name, "RAK4631");
			advertised = node.sendAdvert(secondsNow(), ad, true);
		}
		meshcore::NodeEvent e;
		uint8_t buf[185];
		while (node.takeEvent(&e, buf, sizeof buf)) printEvent(e, buf);
	}
}

int main(void) {
	printk("MeshCore node on the RAK4631\n");
	osThreadAttr_t attr;
	memset(&attr, 0, sizeof attr);
	attr.name = "mesh";
	attr.stack_mem = meshStack;
	attr.stack_size = K_THREAD_STACK_SIZEOF(meshStack);
	attr.priority = osPriorityNormal;
	if (osThreadNew(meshThread, nullptr, &attr) == nullptr) printk("osThreadNew failed\n");
	return 0;
}
