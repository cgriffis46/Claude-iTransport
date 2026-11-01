/*
 * bringup.cpp — brings the network hardware up one step at a time,
 * saying on the log what each step found and, when one fails, what to
 * look at. Then it starts the test services and logs statistics.
 *
 *   W5500:  hardware reset; VERSIONR, register write/read-back and a
 *           2 KB DMA transfer at each SPI speed, slowest first, to find
 *           the fastest the wiring carries; INT idle level; PHY link;
 *           then the driver, DHCP, and the services.
 *   ESP-AT: the driver's own start-up (reset pin, AT, AT+GMR), joining
 *           the network, then the echo service.
 *   ATWINC1500: the driver's own start-up (RESET_N, the SPI, the boot
 *           handshake, the firmware's version), joining the network,
 *           then the echo service; why it stopped, if it does.
 *   Both:   a DNS lookup and the time (SNTP), once there is an address.
 *   After:  link lost / back, a new address, the clock set again.
 *   HMI:    (BRINGUP_HMI) the I2C1 scan, then the OLED, the LPS35HW and
 *           the HMI start first, so the display runs while the network
 *           comes up; the loop hands it the network's figures.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "board.h"
#include "config.h"
#include "log.h"
#include "services.h"
#if BRINGUP_HMI
#include "hmi.h"
#endif
#include "Stm32HalSpiBlockTransport.h"
#include "Stm32HalUartTransport.h"
#include "W5500.h"
#include "W5500Probe.h"
#include "EspAt.h"
#include "Winc1500.h"
#include "xEthernet.h"
#include "xWifi.h"

namespace {

const char *ipStr(const IpAddress &a, char *buf) {
	snprintf(buf, 16, "%u.%u.%u.%u", a.b[0], a.b[1], a.b[2], a.b[3]);
	return buf;
}

unsigned prefixLen(const IpAddress &m) {
	unsigned n = 0;
	for (int i = 0; i < 4; ++i) for (int b = 7; b >= 0; --b) n += (m.b[i] >> b) & 1;
	return n;
}

#if BRINGUP_WIFI || BRINGUP_WINC
// config.h's placeholder still in place: nothing set the network to join.
bool wifiUnset(const char *tag) {
	if (strcmp(WIFI_SSID, "your-ssid") != 0) return false;
	log_printf("[%s] no network to join: copy Core/Inc/wifi_secrets.h.example to wifi_secrets.h and fill it in "
	           "(or -DWIFI_SSID/-DWIFI_PASS), then rebuild. The module checks above still count.", tag);
	return true;
}
#endif

void logAddress(const char *tag, const NetConfig &a) {
	char ip[16], gw[16], dns[16];
	log_printf("[%s] address %s/%u, gateway %s, dns %s (%s)", tag, ipStr(a.ip, ip), prefixLen(a.subnet),
	           ipStr(a.gateway, gw), ipStr(a.dns, dns), a.dhcp ? "DHCP" : "static");
}

// Unix ms as "YYYY-MM-DD hh:mm:ss.mmm UTC" (civil from days, H. Hinnant).
const char *utcStr(uint64_t unixMs, char *buf, size_t n) {
	const int64_t days = static_cast<int64_t>(unixMs / 86400000u);
	const uint32_t msOfDay = static_cast<uint32_t>(unixMs % 86400000u);
	const int64_t z = days + 719468;
	const int64_t era = z / 146097;
	const unsigned doe = static_cast<unsigned>(z - era * 146097);
	const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const unsigned mp = (5 * doy + 2) / 153;
	const unsigned d = doy - (153 * mp + 2) / 5 + 1;
	const unsigned m = mp < 10 ? mp + 3 : mp - 9;
	const long y = static_cast<long>(yoe) + static_cast<long>(era) * 400 + (m <= 2);
	snprintf(buf, n, "%04ld-%02u-%02u %02lu:%02lu:%02lu.%03lu UTC", y, m, d,
	         static_cast<unsigned long>(msOfDay / 3600000), static_cast<unsigned long>(msOfDay / 60000 % 60),
	         static_cast<unsigned long>(msOfDay / 1000 % 60), static_cast<unsigned long>(msOfDay % 1000));
	return buf;
}

// The interface's DNS and time, each with what to check if it fails.
void checkDnsAndTime(xNetInterface &net, const char *tag) {
	IpAddress ip;
	char a[16], when[40];
	uint32_t t0 = osKernelGetTickCount();
	if (net.resolve("pool.ntp.org", ip, 12000)) {
		log_printf("[%s] DNS: pool.ntp.org is %s (%lu ms)", tag, ip.format(a),
		           static_cast<unsigned long>(osKernelGetTickCount() - t0));
	} else {
		log_printf("[%s] DNS: no answer for pool.ntp.org from %s. Is the DNS server right (DHCP, or NetConfig::dns)?",
		           tag, net.address().dns.format(a));
	}
	t0 = osKernelGetTickCount();
	if (net.syncTime(20000)) {
		log_printf("[%s] time: %s (%lu ms)", tag, utcStr(net.unixTimeMs(), when, sizeof when),
		           static_cast<unsigned long>(osKernelGetTickCount() - t0));
	} else {
		log_printf("[%s] time: no answer from the NTP server%s. UDP 123 blocked? Carrying on without the time.", tag,
		           net.address().ntp.isZero() ? " (pool.ntp.org)" : " (from DHCP)");
	}
}

void netThread(void *arg) {
	static_cast<xNetInterface *>(arg)->run();
}

void startNetThread(xNetInterface &net, const char *name) {
	osThreadAttr_t a = {};
	a.name = name;
	a.stack_size = 1024;
	a.priority = osPriorityAboveNormal;	// above the threads it serves
	osThreadNew(netThread, &net, &a);
}

// Waits for an interface event, saying so every few seconds.
template <typename F>
bool waitFor(const char *tag, const char *what, uint32_t ms, F done) {
	const uint32_t t0 = osKernelGetTickCount();
	uint32_t said = t0;
	while (!done(500)) {
		const uint32_t now = osKernelGetTickCount();
		if (now - t0 >= ms) return false;
		if (now - said >= 3000) {
			log_printf("[%s] still waiting for %s...", tag, what);
			said = now;
		}
	}
	return true;
}

#if BRINGUP_ETH
typedef W5500::w5500<Stm32HalSpiBlockTransport> Chip;
Chip *g_chip = nullptr;
xEthernet *g_eth = nullptr;
ServiceStats g_ethStats = {};

const char *prescName(uint32_t p) {
	switch (p) {
	case SPI_BAUDRATEPRESCALER_2: return "/2";
	case SPI_BAUDRATEPRESCALER_4: return "/4";
	case SPI_BAUDRATEPRESCALER_8: return "/8";
	case SPI_BAUDRATEPRESCALER_16: return "/16";
	case SPI_BAUDRATEPRESCALER_32: return "/32";
	case SPI_BAUDRATEPRESCALER_64: return "/64";
	case SPI_BAUDRATEPRESCALER_128: return "/128";
	default: return "/256";
	}
}

// The W5500 and its wiring, on a bare transport, before the driver.
// Leaves SPI1 at the fastest speed that passed. false: nothing passed.
bool ethProbe(osMutexId_t spiMutex) {
	static Stm32HalSpiBlockTransport spi(&hspi1, W5500_CS_GPIO_Port, W5500_CS_Pin, spiMutex);
	W5500::w5500_probe probe(spi, board_ms, 200);
	typedef W5500::w5500_probe::Result R;
	static uint8_t scratch[2048];

	log_printf("[eth] W5500: pulsing RSTn (PA3)");
	board_w5500_reset();

	const uint32_t speeds[] = {SPI_BAUDRATEPRESCALER_256, SPI_BAUDRATEPRESCALER_32,
	                           SPI_BAUDRATEPRESCALER_8, SPI_BAUDRATEPRESCALER_4, SPI_BAUDRATEPRESCALER_2};
	uint32_t best = 0;
	bool any = false;
	for (uint32_t p : speeds) {
		if (p < SPI_FASTEST_PRESCALER) break;	// faster than allowed
		board_spi_set_prescaler(p);
		uint8_t v = 0;
		R r = probe.version(v);
		if (r == R::Ok) r = probe.writeRead();
		if (r == R::Ok) r = probe.bufferTest(scratch, sizeof scratch);
		const unsigned long khz = board_spi_hz() / 1000;
		if (r == R::Ok) {
			log_printf("[eth] SPI %s (%lu kHz): VERSIONR 0x%02X, write/read-back, 2 KB DMA transfer: ok", prescName(p), khz, v);
			best = p;
			any = true;
		} else {
			log_printf("[eth] SPI %s (%lu kHz): FAILED: %s", prescName(p), khz, W5500::w5500_probe::describe(r));
			if (r == R::Corrupt) log_printf("[eth]   first bad byte at offset %u", static_cast<unsigned>(probe.badAt()));
			if (r == R::WrongVersion || r == R::ReadsZero || r == R::ReadsOnes) log_printf("[eth]   VERSIONR read 0x%02X", v);
			if (!any) {
				log_printf("[eth] the W5500 doesn't answer at the slowest speed: a wiring or power problem, not speed.");
				log_printf("[eth]   3.3 V and GND to the module; SCK PA5 [A4], MISO PA6 [A5], MOSI PA7 [A6], CS PA4 [A3], RSTn PA3 [A2].");
				return false;
			}
			break;	// faster won't do better
		}
	}
	board_spi_set_prescaler(best);
	log_printf("[eth] running SPI at %lu kHz", static_cast<unsigned long>(board_spi_hz() / 1000));
	if (!(hspi1.hdmarx && hspi1.hdmatx)) log_printf("[eth] warning: SPI1 has no DMA linked; large transfers go by interrupt");

	if (HAL_GPIO_ReadPin(W5500_INT_GPIO_Port, W5500_INT_Pin) == GPIO_PIN_SET) {
		log_printf("[eth] INT (PA1 [A1]) idles high: ok");
	} else {
		log_printf("[eth] warning: INT (PA1 [A1]) is low with nothing pending: not connected? The driver still works by polling.");
	}

	uint8_t phy = 0;
	if (probe.phy(phy) == R::Ok) {
		if (phy & 1) log_printf("[eth] PHY: link up, %s Mbps, %s duplex", (phy & 2) ? "100" : "10", (phy & 4) ? "full" : "half");
		else log_printf("[eth] PHY: no link yet (cable? switch port? link LEDs on the jack?)");
	}
	return true;
}

void ethStart() {
	static osMutexId_t spiMutex = osMutexNew(nullptr);
	if (!ethProbe(spiMutex)) {
		log_printf("[eth] stopped here. Fix the wiring and reset the board.");
		return;
	}

	const uint32_t uid = HAL_GetUIDw0() ^ HAL_GetUIDw1() ^ HAL_GetUIDw2();
	static W5500::w5500_param_t param = [uid] {
		W5500::w5500_param_t p;
		for (int i = 0; i < 8; ++i) p.rxBufKb[i] = p.txBufKb[i] = (i < 5 || i == W5500::w5500_service_socket) ? 2 : 0;
		p.pollMs = 100;			// INT is wired: polling is a backstop
		p.seed = uid;
		return p;
	}();
	static Chip chip(param, &hspi1, W5500_CS_GPIO_Port, W5500_CS_Pin, spiMutex);
	xNetInterface::Config cfg;
	cfg.maxSockets = 5;			// echo, discard, chargen, time, and one spare
	static xEthernet eth(chip, cfg);
	g_chip = &chip;

	NetConfig net;
	net.mac = MacAddress(0x02, 0x08, 0xDC, static_cast<uint8_t>(uid >> 16), static_cast<uint8_t>(uid >> 8),
	                     static_cast<uint8_t>(uid));
	net.dhcp = ETH_DHCP;
	if (!net.dhcp) {
		net.ip = IpAddress(ETH_STATIC_IP);
		net.gateway = IpAddress(ETH_STATIC_GW);
		net.subnet = IpAddress(ETH_STATIC_MASK);
	}
	log_printf("[eth] MAC 02:08:DC:%02X:%02X:%02X (from the MCU's unique ID)", net.mac.b[3], net.mac.b[4], net.mac.b[5]);
	if (!eth.begin(net)) {
		log_printf("[eth] begin() failed: FreeRTOS heap too small");
		return;
	}
	g_eth = &eth;	// the EXTI callback may use it from here
	startNetThread(eth, "eth");

	const uint32_t t0 = osKernelGetTickCount();
	if (!waitFor("eth", "the driver", 5000, [&](uint32_t ms) { return eth.waitReady(ms); })) {
		log_printf("[eth] driver not ready after 5 s; failures so far: %lu", static_cast<unsigned long>(chip.stats().failures));
		return;
	}
	log_printf("[eth] driver ready in %lu ms", static_cast<unsigned long>(osKernelGetTickCount() - t0));
	if (!waitFor("eth", "a link", 30000, [&](uint32_t ms) { return eth.waitLinkUp(ms); })) {
		log_printf("[eth] no link after 30 s: carrying on; it comes up when a cable is plugged in");
	}
	if (!waitFor("eth", net.dhcp ? "a DHCP lease" : "the address", 30000, [&](uint32_t ms) { return eth.waitAddress(ms); })) {
		log_printf("[eth] no address after 30 s%s", net.dhcp ? ": is there a DHCP server on this network? Still asking." : "");
	} else {
		log_printf("[eth] address in %lu ms", static_cast<unsigned long>(osKernelGetTickCount() - t0));
		logAddress("eth", eth.address());
	}
	if (eth.hasAddress()) checkDnsAndTime(eth, "eth");
	services_start(eth, "eth", g_ethStats, SERVICE_ALL);
	log_printf("[eth] services: echo :7, discard :9, chargen :19, time :37");
}
#endif

#if BRINGUP_WIFI
typedef ESPAT::espat<Stm32HalUartTransport> Esp;
Esp *g_esp = nullptr;
xWifi *g_wifi = nullptr;
ServiceStats g_wifiStats = {};

void wifiStart() {
	static ESPAT::espat_param_t param = [] {
		ESPAT::espat_param_t p;
		p.hardReset = [](bool asserted) { board_esp_enable(!asserted); };
		return p;
	}();
	static Esp esp(param, &huart1);
	xNetInterface::Config cfg;
	cfg.maxSockets = 2;			// echo and one spare
	static xWifi wifi(esp, cfg);
	g_esp = &esp;
	g_wifi = &wifi;

	NetConfig net;
	net.dhcp = true;
	if (!wifi.begin(net)) {
		log_printf("[wifi] begin() failed: FreeRTOS heap too small");
		return;
	}
	startNetThread(wifi, "wifi");
	log_printf("[wifi] ESP-AT module on USART1 at %lu baud, EN on PA8 [D9]", static_cast<unsigned long>(ESP_BAUD));

	uint32_t t0 = osKernelGetTickCount();
	if (!waitFor("wifi", "the module", 15000, [&](uint32_t ms) { return wifi.waitReady(ms); })) {
		const ESPAT::espat_stats_t st = esp.stats();
		log_printf("[wifi] the module never answered \"AT\" (%lu commands sent, %lu failures).",
		           static_cast<unsigned long>(st.commands), static_cast<unsigned long>(st.failures));
		log_printf("[wifi]   TX/RX crossed? module TX -> PA10 [D0], module RX <- PA9 [D1]. Baud %lu? EN high? "
		           "3.3 V supply good for 500 mA peaks?", static_cast<unsigned long>(ESP_BAUD));
		return;
	}
	log_printf("[wifi] module ready in %lu ms: %s", static_cast<unsigned long>(osKernelGetTickCount() - t0),
	           esp.firmware()[0] ? esp.firmware() : "(no AT+GMR version line)");

	if (wifiUnset("wifi")) return;
	t0 = osKernelGetTickCount();
	log_printf("[wifi] joining \"%s\"...", WIFI_SSID);
	if (!wifi.join(WIFI_SSID, WIFI_PASS, 30000)) {
		log_printf("[wifi] join failed: SSID/passphrase (config.h, or -DWIFI_SSID/-DWIFI_PASS), 2.4 GHz network, in range?");
		return;
	}
	if (wifi.waitAddress(5000)) {
		log_printf("[wifi] joined in %lu ms", static_cast<unsigned long>(osKernelGetTickCount() - t0));
		logAddress("wifi", wifi.address());
	}
	checkDnsAndTime(wifi, "wifi");
	services_start(wifi, "wifi", g_wifiStats, SERVICE_ECHO);
	log_printf("[wifi] services: echo :7");
}
#endif

#if BRINGUP_WINC
typedef WINC1500::winc1500<Stm32HalSpiBlockTransport> Winc;
Winc *g_winc = nullptr;
xWifi *g_wincIf = nullptr;
ServiceStats g_wincStats = {};

// What to look at when the module didn't start.
// What MISO brought back while the driver waited for its commands' echo:
// all 0x00, all 0xFF and varying bits point at different faults.
void wincMiso(const WINC1500::winc_stats_t &st) {
	if (st.echoMisses == 0) return;
	const unsigned long n = static_cast<unsigned long>(st.echoMisses);
	if (st.echoOr == 0x00) {
		log_printf("[winc]   MISO read 0x00 every time (%lu bytes): nothing drives it, it is held low, or it is joined to "
		           "MOSI (0x00 goes out while reading). Check MISO PA6 [A5] to the module alone, its 3.3 V, RESET_N high.", n);
	} else if (st.echoAnd == 0xFF) {
		log_printf("[winc]   MISO read 0xFF every time (%lu bytes): pulled up, the module silent. "
		           "Check its 3.3 V, CHIP_EN and RESET_N high, MISO to the module's MISO pin.", n);
	} else {
		log_printf("[winc]   MISO varied (%lu bytes; bits ever 1 0x%02X, always 1 0x%02X, last 0x%02X), never the echo:", n,
		           st.echoOr, st.echoAnd, st.echoLast);
		log_printf("[winc]   MOSI/MISO swapped or touching, SCK not reaching the module, or noise "
		           "(shorter wires, a ground wire, -DWINC_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32).");
	}
}

void wincWhy(const Winc &winc) {
	typedef WINC1500::winc_error_t E;
	const WINC1500::winc_stats_t st = winc.stats();
	switch (winc.error()) {
	case E::no_chip:
		log_printf("[winc] no answer on SPI1 (%lu transfers, %lu retried after an SPI reset).",
		           static_cast<unsigned long>(st.transfers), static_cast<unsigned long>(st.spiRetries));
		log_printf("[winc]   3.3 V and GND (the module draws 300 mA peaks); SCK PA5 [A4], MISO PA6 [A5], MOSI PA7 [A6], "
		           "CS PA4 [A3], RESET_N PA3 [A2]; CHIP_EN and WAKE tied to 3.3 V.");
		wincMiso(st);
		break;
	case E::wrong_chip:
		log_printf("[winc] chip ID 0x%06lX is not an ATWINC1500 (0x1002B0 / 0x1003A0 expected): another module on SPI1?",
		           static_cast<unsigned long>(winc.chipId()));
		break;
	case E::boot_timeout:
		log_printf("[winc] the boot ROM never said it was ready: power? A module with no firmware in its flash?");
		break;
	case E::firmware_timeout:
		log_printf("[winc] the firmware never started: corrupt flash? Re-flash it with Microchip's or Arduino's updater.");
		break;
	case E::firmware_too_old:
		log_printf("[winc] firmware %u.%u.%u is older than 19.5.0: update it (Arduino IDE: WiFi101 / WiFiNINA firmware updater).",
		           winc.firmware().major, winc.firmware().minor, winc.firmware().patch);
		break;
	case E::firmware_too_new:
		log_printf("[winc] firmware %u.%u.%u needs a newer host driver than 19.5.2.", winc.firmware().major,
		           winc.firmware().minor, winc.firmware().patch);
		break;
	case E::bus:
		log_printf("[winc] SPI accesses kept failing (%lu retries): wiring, or too fast? Try -DWINC_SPI_PRESCALER=SPI_BAUDRATEPRESCALER_32.",
		           static_cast<unsigned long>(st.spiRetries));
		break;
	default:
		log_printf("[winc] not started yet (%lu transfers)", static_cast<unsigned long>(st.transfers));
	}
}

void wincStart() {
	static osMutexId_t spiMutex = osMutexNew(nullptr);
	board_spi_set_prescaler(WINC_SPI_PRESCALER);
	static WINC1500::winc_param_t param = [] {
		WINC1500::winc_param_t p;
		p.hardReset = [](bool asserted) { board_reset_pin(asserted ? 1 : 0); };
		p.pollMs = 100;			// IRQN is wired: polling is a backstop
		p.sockets = 2;
		return p;
	}();
	static Winc winc(param, &hspi1, W5500_CS_GPIO_Port, W5500_CS_Pin, spiMutex);
	xNetInterface::Config cfg;
	cfg.maxSockets = 2;			// echo and one spare
	cfg.rxBufBytes = 1400;		// a whole receive from the module
	static xWifi wifi(winc, cfg);
	g_winc = &winc;

	NetConfig net;
	net.dhcp = true;
	if (!wifi.begin(net)) {
		log_printf("[winc] begin() failed: FreeRTOS heap too small");
		return;
	}
	g_wincIf = &wifi;	// the EXTI callback may use it from here
	startNetThread(wifi, "winc");
	log_printf("[winc] ATWINC1500 on SPI1 at %lu kHz: CS PA4 [A3], IRQN PA1 [A1], RESET_N PA3 [A2]",
	           static_cast<unsigned long>(board_spi_hz() / 1000));

	uint32_t t0 = osKernelGetTickCount();
	if (!waitFor("winc", "the module", 10000, [&](uint32_t ms) { return wifi.waitReady(ms); })) {
		wincWhy(winc);
		log_printf("[winc] stopped here; the driver keeps trying every second.");
		return;
	}
	const MacAddress mac = winc.mac();
	log_printf("[winc] module ready in %lu ms: chip 0x%06lX, firmware %u.%u.%u, MAC %02X:%02X:%02X:%02X:%02X:%02X",
	           static_cast<unsigned long>(osKernelGetTickCount() - t0), static_cast<unsigned long>(winc.chipId()),
	           winc.firmware().major, winc.firmware().minor, winc.firmware().patch, mac.b[0], mac.b[1], mac.b[2],
	           mac.b[3], mac.b[4], mac.b[5]);
	if (HAL_GPIO_ReadPin(W5500_INT_GPIO_Port, W5500_INT_Pin) == GPIO_PIN_RESET && winc.stats().interrupts == 0) {
		log_printf("[winc] note: IRQN (PA1 [A1]) is low: a message waiting, or not connected (it works by polling, slower).");
	}

	if (wifiUnset("winc")) return;
	t0 = osKernelGetTickCount();
	log_printf("[winc] joining \"%s\"...", WIFI_SSID);
	if (!wifi.join(WIFI_SSID, WIFI_PASS, 30000)) {
		log_printf("[winc] join failed (reason %u: 1 no such network, 3 wrong passphrase): SSID/passphrase (config.h, "
		           "or -DWIFI_SSID/-DWIFI_PASS), 2.4 GHz network, in range?", winc.joinError());
		return;
	}
	if (wifi.waitAddress(5000)) {
		log_printf("[winc] joined in %lu ms, RSSI %d dBm", static_cast<unsigned long>(osKernelGetTickCount() - t0), winc.rssi());
		logAddress("winc", wifi.address());
	}
	checkDnsAndTime(wifi, "winc");
	services_start(wifi, "winc", g_wincStats, SERVICE_ECHO);
	log_printf("[winc] services: echo :7");
}
#endif

// Link, address and clock changes after start-up, each logged once when the
// loop below sees it (polled every 500 ms: a drop shorter than that can be
// missed). The drivers rejoin and xNetInterface sets the time again by
// themselves; this only says so.
struct LinkWatch {
	xNetInterface *net;
	const char *tag;
	bool link, addr;
	uint32_t downAt;		// tick the link was seen lost
	uint64_t unixMs;		// the clock at the last poll, 0 not set
	uint32_t tick;			// and the tick then
};

void watchStart(LinkWatch &w, xNetInterface *net, const char *tag) {
	w.net = net;
	w.tag = tag;
	if (net == nullptr) return;
	w.link = net->linkUp();
	w.addr = net->hasAddress();
	w.downAt = 0;
	w.unixMs = net->unixTimeMs();
	w.tick = osKernelGetTickCount();
}

void watchStep(LinkWatch &w) {
	if (w.net == nullptr) return;
	const uint32_t now = osKernelGetTickCount();
	const bool link = w.net->linkUp();
	if (link != w.link) {
		w.link = link;
		if (!link) {
			w.downAt = now;
			log_printf("[%s] link lost; the driver rejoins by itself", w.tag);
		} else {
			log_printf("[%s] link back after %lu ms", w.tag, static_cast<unsigned long>(now - w.downAt));
		}
	}
	const bool addr = w.net->hasAddress();
	if (addr != w.addr) {
		w.addr = addr;
		if (addr) logAddress(w.tag, w.net->address());
		else log_printf("[%s] address gone", w.tag);
	}
	// The clock moved by more than the tick did: it was set (again).
	const uint64_t unixMs = w.net->unixTimeMs();
	if (unixMs != 0) {
		char when[40];
		if (w.unixMs == 0) {
			log_printf("[%s] time: %s", w.tag, utcStr(unixMs, when, sizeof when));
		} else {
			const int64_t step = static_cast<int64_t>(unixMs - w.unixMs) - static_cast<int64_t>(now - w.tick);
			if (step > 50 || step < -50) {
				log_printf("[%s] time: %s (stepped %ld ms)", w.tag, utcStr(unixMs, when, sizeof when),
				           static_cast<long>(step));
			}
		}
	}
	w.unixMs = unixMs;
	w.tick = now;
}

#if BRINGUP_HMI
// The figures the display shows, from whichever interface this build has.
void hmiStep(uint32_t upMs) {
	hmi_status_t s = {};
	s.link = -1;
	s.rssi = NAN;
	xNetInterface *net = nullptr;
#if BRINGUP_ETH
	net = g_eth;
	s.connections = static_cast<int32_t>(g_ethStats.connections);
#endif
#if BRINGUP_WINC
	net = g_wincIf;
	s.connections = static_cast<int32_t>(g_wincStats.connections);
	if (g_winc && g_wincIf && g_wincIf->linkUp()) s.rssi = g_winc->rssi();
#endif
	if (net != nullptr) {
		s.link = net->linkUp() ? 1 : 0;
		if (net->hasAddress()) memcpy(s.ip, net->address().ip.b, 4);
		s.unixMs = net->unixTimeMs();
	}
	s.heapFree = static_cast<int32_t>(xPortGetFreeHeapSize());
	s.upMs = upMs;
	hmi_update(&s);
}
#endif

void statsLine(uint32_t upMs) {
	uint64_t now = 0;
#if BRINGUP_ETH
	if (g_eth) now = g_eth->unixTimeMs();
#endif
#if BRINGUP_WIFI
	if (now == 0 && g_wifi) now = g_wifi->unixTimeMs();
#endif
#if BRINGUP_WINC
	if (now == 0 && g_wincIf) now = g_wincIf->unixTimeMs();
#endif
	char when[40];
	log_printf("[stats] up %lu s, %s, heap free %u (lowest %u)", static_cast<unsigned long>(upMs / 1000),
	           now ? utcStr(now, when, sizeof when) : "time not set",
	           static_cast<unsigned>(xPortGetFreeHeapSize()), static_cast<unsigned>(xPortGetMinimumEverFreeHeapSize()));
#if BRINGUP_ETH
	if (g_chip && g_eth) {
		const W5500::w5500_stats_t s = g_chip->stats();
		char ip[16];
		log_printf("[stats] eth: link %s, %s, spi %lu xfers, %lu restarts, %lu irqs, rx %lu B, tx %lu B, %lu connections",
		           g_eth->linkUp() ? "up" : "DOWN", ipStr(g_eth->address().ip, ip), static_cast<unsigned long>(s.transfers),
		           static_cast<unsigned long>(s.failures), static_cast<unsigned long>(s.interrupts),
		           static_cast<unsigned long>(s.rxBytes), static_cast<unsigned long>(s.txBytes),
		           static_cast<unsigned long>(g_ethStats.connections));
	}
#endif
#if BRINGUP_WIFI
	if (g_esp) {
		const ESPAT::espat_stats_t s = g_esp->stats();
		log_printf("[stats] wifi: %lu commands, %lu timeouts, %lu restarts, %lu uart overflows, rx %lu B, tx %lu B, %lu connections",
		           static_cast<unsigned long>(s.commands), static_cast<unsigned long>(s.timeouts),
		           static_cast<unsigned long>(s.failures), static_cast<unsigned long>(s.rxOverflows),
		           static_cast<unsigned long>(s.rxBytes), static_cast<unsigned long>(s.txBytes),
		           static_cast<unsigned long>(g_wifiStats.connections));
	}
#endif
#if BRINGUP_WINC
	if (g_winc) {
		const WINC1500::winc_stats_t s = g_winc->stats();
		log_printf("[stats] winc: rssi %d, spi %lu xfers (%lu retried), %lu restarts, %lu irqs, msgs %lu in %lu out, "
		           "%lu buffer waits, rx %lu B, tx %lu B, %lu connections",
		           g_winc->rssi(), static_cast<unsigned long>(s.transfers), static_cast<unsigned long>(s.spiRetries),
		           static_cast<unsigned long>(s.failures), static_cast<unsigned long>(s.interrupts),
		           static_cast<unsigned long>(s.messagesIn), static_cast<unsigned long>(s.messagesOut),
		           static_cast<unsigned long>(s.allocWaits), static_cast<unsigned long>(s.rxBytes),
		           static_cast<unsigned long>(s.txBytes), static_cast<unsigned long>(g_wincStats.connections));
		if (s.inits == 0) wincMiso(s);	// never started: what MISO says, each time
	}
#endif
}

void bringupThread(void *) {
	log_printf("%s", "");
	log_printf("=== iNetTransport bring-up: NUCLEO-L432KC ===");
	log_printf("SYSCLK %lu MHz, LSE %s, reset cause: %s", static_cast<unsigned long>(HAL_RCC_GetSysClockFreq() / 1000000),
	           board_lse_ok() ? "running (MSI trimmed)" : "not running (MSI untrimmed)", board_reset_cause());
	log_printf("building: Ethernet (W5500) %s, Wi-Fi (ESP-AT) %s, Wi-Fi (ATWINC1500) %s", BRINGUP_ETH ? "yes" : "no",
	           BRINGUP_WIFI ? "yes" : "no", BRINGUP_WINC ? "yes" : "no");

#if BRINGUP_HMI
	hmi_start();
#endif
#if BRINGUP_ETH
	ethStart();
#endif
#if BRINGUP_WIFI
	wifiStart();
#endif
#if BRINGUP_WINC
	wincStart();
#endif

	// Link changes from here on (start-up logged its own).
	LinkWatch watch[3] = {};
#if BRINGUP_ETH
	watchStart(watch[0], g_eth, "eth");
#endif
#if BRINGUP_WIFI
	watchStart(watch[1], g_wifi, "wifi");
#endif
#if BRINGUP_WINC
	watchStart(watch[2], g_wincIf, "winc");
#endif

	// Heartbeat on LD3, statistics every STATS_PERIOD_MS.
	const uint32_t t0 = osKernelGetTickCount();
	uint32_t lastStats = t0;
	for (;;) {
		osDelay(500);
		HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
		for (LinkWatch &w : watch) watchStep(w);
		const uint32_t now = osKernelGetTickCount();
#if BRINGUP_HMI
		hmiStep(now - t0);
#endif
		if (now - lastStats >= STATS_PERIOD_MS) {
			lastStats = now;
			statsLine(now - t0);
		}
	}
}

} // namespace

extern "C" void HAL_GPIO_EXTI_Callback(uint16_t pin) {
#if BRINGUP_ETH
	if (pin == W5500_INT_Pin && g_eth != nullptr) g_eth->interruptFromIsr();
#elif BRINGUP_WINC
	if (pin == W5500_INT_Pin && g_wincIf != nullptr) g_wincIf->interruptFromIsr();	// IRQN: same pin
#else
	(void)pin;
#endif
}

void bringup_start() {
	osThreadAttr_t a = {};
	a.name = "bringup";
	a.stack_size = 2048;
	a.priority = osPriorityNormal;
	osThreadNew(bringupThread, nullptr, &a);
}
