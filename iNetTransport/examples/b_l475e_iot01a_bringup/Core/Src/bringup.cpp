/*
 * bringup.cpp — brings the B-L475E-IOT01A's Wi-Fi (the Inventek ISM43362
 * on SPI3) up one step at a time, saying on the log what each step found
 * and, when one fails, what to look at:
 *
 *   0. the QSPI flash (the MX25R6435F) and LittleFS on it (flash.cpp);
 *   1. the module: RSTN, the prompt, its firmware (I?) and MAC (Z5);
 *   2. joining the network (C1..C4, C0), the address the module's DHCP got;
 *   3. a DNS lookup (D0). The module gives no time (no SNTP command is
 *      known), so there is none here;
 *   4. the echo service on port 7, WIFI_ECHO_CLIENTS clients at once, for
 *      iNetTransport/tools/net_bringup.py; or, in the AWS build
 *      (BRINGUP_AWS), AWS IoT Core over MQTT on mutual TLS (aws.cpp);
 *   5. a statistics line every STATS_PERIOD_MS.
 */

#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "board.h"
#include "config.h"
#include "log.h"
#include "flash.h"
#include "services.h"
#if BRINGUP_AWS
#include "aws.h"
#endif
#include "Stm32EsWifiSpiBus.h"
#include "Ism43362.h"
#include "xWifi.h"

namespace {

Stm32EsWifiSpiBus *g_bus = nullptr;
eswifi::Ism43362 *g_chip = nullptr;
xWifi *g_wifi = nullptr;
ServiceStats g_stats = {};

const char *ipStr(const IpAddress &a, char *buf) {
	snprintf(buf, 16, "%u.%u.%u.%u", a.b[0], a.b[1], a.b[2], a.b[3]);
	return buf;
}

unsigned prefixLen(const IpAddress &m) {
	unsigned n = 0;
	for (int i = 0; i < 4; ++i) for (int b = 7; b >= 0; --b) n += (m.b[i] >> b) & 1;
	return n;
}

void logAddress(const NetConfig &a) {
	char ip[16], gw[16], dns[16];
	log_printf("[wifi] address %s/%u, gateway %s, dns %s (the module's DHCP)", ipStr(a.ip, ip), prefixLen(a.subnet),
	           ipStr(a.gateway, gw), ipStr(a.dns, dns));
}

void netThread(void *arg) {
	static_cast<xNetInterface *>(arg)->run();
}

void startNetThread(xNetInterface &net) {
	osThreadAttr_t a = {};
	a.name = "wifi";
	a.stack_size = 1024;
	a.priority = osPriorityAboveNormal;   // above the threads it serves
	osThreadNew(netThread, &net, &a);
}

// Waits for an interface event, saying so every few seconds.
template <typename F>
bool waitFor(const char *what, uint32_t ms, F done) {
	const uint32_t t0 = osKernelGetTickCount();
	uint32_t said = t0;
	while (!done(500)) {
		const uint32_t now = osKernelGetTickCount();
		if (now - t0 >= ms) return false;
		if (now - said >= 3000) {
			log_printf("[wifi] still waiting for %s...", what);
			said = now;
		}
	}
	return true;
}

void logChipStats(const char *prefix) {
	const eswifi::Stats s = g_chip->stats();
	log_printf("%s%lu commands, %lu errors, %lu timeouts, %lu resets, READY rose %lu times, %lu transfers aborted",
	           prefix, static_cast<unsigned long>(s.commands), static_cast<unsigned long>(s.errors),
	           static_cast<unsigned long>(s.timeouts), static_cast<unsigned long>(s.restarts),
	           static_cast<unsigned long>(g_bus->esReadyRises()), static_cast<unsigned long>(g_bus->aborts()));
}

// What to look at when the module didn't start.
void whyNotReady() {
	logChipStats("[wifi] ");
	if (g_bus->esReadyRises() == 0) {
		log_printf("[wifi]   READY (PE1) never rose: the module isn't running. RSTN (PE8) high? Its 3.3 V? "
		           "Try -DWIFI_WAKE_HIGH=1 (WAKEUP, PB13, high as Zephyr drives it).");
	} else {
		log_printf("[wifi]   READY rises but no command was answered: SPI3 (PC10/PC11/PC12) or its speed "
		           "(-DWIFI_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32), or the module's firmware.");
	}
}

void wifiStart() {
	static const Stm32EsWifiPins pins = {
		WIFI_CS_GPIO_Port, WIFI_CS_Pin,
		WIFI_RST_GPIO_Port, WIFI_RST_Pin,
		WIFI_WAKE_GPIO_Port, WIFI_WAKE_Pin,
		WIFI_READY_GPIO_Port, WIFI_READY_Pin,
		WIFI_WAKE_HIGH != 0,
	};
	static Stm32EsWifiSpiBus bus(&hspi3, pins);
	static eswifi::Ism43362 chip(eswifi::Param(), bus);
	xNetInterface::Config cfg;
	cfg.maxSockets = eswifi::kSockets;   // the echo clients and one spare
	cfg.rxBufBytes = 1460;               // one R0's worth
	cfg.ntpIntervalMs = 0;               // the module gives no time
	static xWifi wifi(chip, cfg);
	bus.begin();
	g_bus = &bus;
	g_chip = &chip;

	NetConfig net;
	net.dhcp = true;                     // the module's own DHCP; no static address
	if (!wifi.begin(net)) {
		log_printf("[wifi] begin() failed: FreeRTOS heap too small");
		return;
	}
	g_wifi = &wifi;
	startNetThread(wifi);
	log_printf("[wifi] ISM43362 on SPI3 at %lu kHz, 16-bit words: CS PE0, RSTN PE8, WAKEUP PB13 %s, READY PE1",
	           static_cast<unsigned long>(board_spi_hz() / 1000), WIFI_WAKE_HIGH ? "high" : "low");

	uint32_t t0 = osKernelGetTickCount();
	if (!waitFor("the module", 10000, [&](uint32_t ms) { return wifi.waitReady(ms); })) {
		whyNotReady();
		log_printf("[wifi] stopped here; the driver keeps resetting the module every second.");
		return;
	}
	const MacAddress mac = chip.mac();
	log_printf("[wifi] module ready in %lu ms: firmware %s, MAC %02X:%02X:%02X:%02X:%02X:%02X",
	           static_cast<unsigned long>(osKernelGetTickCount() - t0), chip.firmware()[0] ? chip.firmware() : "(none)",
	           mac.b[0], mac.b[1], mac.b[2], mac.b[3], mac.b[4], mac.b[5]);

	if (strcmp(WIFI_SSID, "your-ssid") == 0) {
		log_printf("[wifi] no network to join: copy Core/Inc/wifi_secrets.h.example to wifi_secrets.h and fill it in "
		           "(or -DWIFI_SSID/-DWIFI_PASS), then rebuild. The module checks above still count.");
		return;
	}
	t0 = osKernelGetTickCount();
	log_printf("[wifi] joining \"%s\"...", WIFI_SSID);
	if (!wifi.join(WIFI_SSID, WIFI_PASS, 30000)) {
		log_printf("[wifi] join failed: SSID/passphrase (wifi_secrets.h, or -DWIFI_SSID/-DWIFI_PASS), a 2.4 GHz "
		           "WPA/WPA2 network, in range? The driver tries again every 10 s.");
		logChipStats("[wifi] ");
		return;
	}
	if (wifi.waitAddress(5000)) {
		log_printf("[wifi] joined in %lu ms, RSSI %d dBm", static_cast<unsigned long>(osKernelGetTickCount() - t0),
		           chip.rssi());
		logAddress(wifi.address());
	}

	IpAddress ip;
	char a[16];
	t0 = osKernelGetTickCount();
	if (wifi.resolve("pool.ntp.org", ip, 12000)) {
		log_printf("[wifi] DNS: pool.ntp.org is %s (%lu ms)", ip.format(a),
		           static_cast<unsigned long>(osKernelGetTickCount() - t0));
	} else {
		log_printf("[wifi] DNS: no answer for pool.ntp.org (the module's D0). Its DNS server: %s.",
		           wifi.address().dns.format(a));
	}

#if BRINGUP_AWS
#if defined(AWS_NO_THING)
	log_printf("[aws] no thing to connect as: copy Core/Inc/aws_secrets.h.example to aws_secrets.h and fill it in "
	           "from the AWS IoT console, then rebuild.");
#else
	aws_start(wifi);
#endif
#else
	services_start(wifi, "wifi", g_stats, SERVICE_ECHO, WIFI_ECHO_CLIENTS);
	log_printf("[wifi] services: echo :7, %u clients at once", static_cast<unsigned>(WIFI_ECHO_CLIENTS));
#endif
}


void statsLine(uint32_t upMs) {
	log_printf("[stats] up %lu s, heap free %u (lowest %u)", static_cast<unsigned long>(upMs / 1000),
	           static_cast<unsigned>(xPortGetFreeHeapSize()), static_cast<unsigned>(xPortGetMinimumEverFreeHeapSize()));
	flash_stats();
	if (g_chip == nullptr || g_wifi == nullptr) return;
	const eswifi::Stats s = g_chip->stats();
	char ip[16];
	log_printf("[stats] wifi: link %s, %s, rssi %d, joins %lu, links lost %lu, rx %lu B, tx %lu B, %lu connections",
	           g_wifi->linkUp() ? "up" : "DOWN", ipStr(g_wifi->address().ip, ip), g_chip->rssi(),
	           static_cast<unsigned long>(s.joins), static_cast<unsigned long>(s.linkLosses),
	           static_cast<unsigned long>(s.rxBytes), static_cast<unsigned long>(s.txBytes),
	           static_cast<unsigned long>(g_stats.connections));
	logChipStats("[stats] wifi: ");
#if BRINGUP_AWS
	aws_stats();
	return;
#endif
	log_printf("[stats] wifi: stack used, most: client threads %lu of %lu B, listeners %lu of %lu B",
	           static_cast<unsigned long>(g_stats.clientStackPeak.load()), static_cast<unsigned long>(SERVICE_CLIENT_STACK),
	           static_cast<unsigned long>(g_stats.listenerStackPeak.load()), static_cast<unsigned long>(SERVICE_LISTENER_STACK));
}

void bringupThread(void *) {
	log_printf("%s", "");
	log_printf("=== iNetTransport bring-up: B-L475E-IOT01A QSPI flash + Wi-Fi (ISM43362)%s ===", BRINGUP_AWS ? " + AWS IoT" : "");
	log_printf("SYSCLK %lu MHz, LSE %s, reset cause: %s", static_cast<unsigned long>(HAL_RCC_GetSysClockFreq() / 1000000),
	           board_lse_ok() ? "running (MSI trimmed)" : "not running (MSI untrimmed)", board_reset_cause());

	flash_start();
	wifiStart();

	// Heartbeat on LED2, statistics every STATS_PERIOD_MS.
	const uint32_t t0 = osKernelGetTickCount();
	uint32_t lastStats = t0;
	for (;;) {
		osDelay(500);
		HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
		const uint32_t now = osKernelGetTickCount();
		if (now - lastStats >= STATS_PERIOD_MS) {
			lastStats = now;
			statsLine(now - t0);
		}
	}
}

} // namespace
#if BRINGUP_AWS
int aws_rssi() {
	return g_chip != nullptr ? g_chip->rssi() : 0;
}
#endif

// CMD/DATA READY's rising edge (EXTI1).
extern "C" void HAL_GPIO_EXTI_Callback(uint16_t pin) {
	if (pin == WIFI_READY_Pin && g_bus != nullptr) g_bus->onReadyRiseFromIsr();
}

void bringup_start() {
	osThreadAttr_t a = {};
	a.name = "bringup";
	a.stack_size = 3072;   // LittleFS's calls run on it too
	a.priority = osPriorityNormal;
	osThreadNew(bringupThread, nullptr, &a);
}
