/*
 * bringup.cpp — brings the B-L475E-IOT01A's Wi-Fi (the Inventek ISM43362
 * on SPI3) up one step at a time, saying on the log what each step found
 * and, when one fails, what to look at:
 *
 *   0. the QSPI flash (the MX25R6435F) and LittleFS on it (flash.cpp); the
 *      RTC (clock.cpp); the HTS221 and LPS22HB on I2C2 (sensors.cpp); with
 *      LittleFS and the web HMI, the data log (datalog.cpp);
 *   1. the module: RSTN, the prompt, its firmware (I?) and MAC (Z5);
 *   2. joining the network (C1..C4, C0), the address the module's DHCP got:
 *      with LittleFS, the one stored in /etc/wifi (set at the terminal:
 *      console.cpp, wifisetup.cpp), else WIFI_SSID; steps 3 and 4 run once
 *      the link first has an address, whenever that is;
 *   3. a DNS lookup (D0). The module gives no time (no SNTP command is
 *      known): the RTC is set from an HTTP answer's Date header instead
 *      (clock.cpp's thread, from here on);
 *   4. the echo service on port 7, WIFI_ECHO_CLIENTS clients at once, for
 *      iNetTransport/tools/net_bringup.py, and with BRINGUP_WEB the web HMI
 *      on port 80 (web.cpp: the HMI page from the QSPI flash, the values
 *      below as its tags); or, in the AWS build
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
#include "clock.h"
#include "sensors.h"
#include "datalog.h"
#include "console.h"
#include "wifisetup.h"
#include "services.h"
#if BRINGUP_AWS
#include "aws.h"
#endif
#if BRINGUP_WEB
#include "web.h"
#include "xTagTable.h"
#endif
#if BRINGUP_LOG
#include "HttpLittleFsFiles.h"
#include "resetlog.h"
#include "HttpDate.h"
#endif
#include "Stm32EsWifiSpiBus.h"
#include "Ism43362.h"
#include "xWifi.h"
#include "ram2.h"

namespace {

Stm32EsWifiSpiBus *g_bus = nullptr;
eswifi::Ism43362 *g_chip = nullptr;
xWifi *g_wifi = nullptr;
ServiceStats g_stats = {};

#if BRINGUP_WEB
// The web HMI's tags (hmi/bringup.json): copies the bring-up thread makes
// every half second, each 32 bits or less, so a client thread reads each
// whole without a lock.
struct Values {
	uint32_t days, time, heap, heapMin;
	bool flashOk, link;
	uint32_t boots, usedKb, flashOps, flashFails;
	int32_t rssi;
	uint32_t joins, lost, rxKb, txKb;
	uint32_t requests, errors, active, echoConns;
	float tempC, humidity, pressure, lpsTempC;
	bool htsOk, lpsOk;
	bool timeKnown;
	uint32_t utcDays, utcTime, timeSyncs;
	bool logOn;
	uint32_t logRecords, logWaiting, logFailures, logDeleted, logFreeKb;
};
Values g_v = {};

using idisplay::xTagTable;
const xTagTable::Entry kTags[] = {
	xTagTable::var("sys.days", g_v.days),
	xTagTable::var("sys.time", g_v.time),
	xTagTable::var("sys.heap", g_v.heap),
	xTagTable::var("sys.heap_min", g_v.heapMin),
	xTagTable::var("flash.ok", g_v.flashOk),
	xTagTable::var("flash.boots", g_v.boots),
	xTagTable::var("flash.used_kb", g_v.usedKb),
	xTagTable::var("flash.ops", g_v.flashOps),
	xTagTable::var("flash.fails", g_v.flashFails),
	xTagTable::var("wifi.link", g_v.link),
	xTagTable::var("wifi.rssi", g_v.rssi),
	xTagTable::var("wifi.joins", g_v.joins),
	xTagTable::var("wifi.lost", g_v.lost),
	xTagTable::var("wifi.rx_kb", g_v.rxKb),
	xTagTable::var("wifi.tx_kb", g_v.txKb),
	xTagTable::var("web.requests", g_v.requests),
	xTagTable::var("web.errors", g_v.errors),
	xTagTable::var("web.active", g_v.active),
	xTagTable::var("echo.conns", g_v.echoConns),
	xTagTable::var("env.t_c", g_v.tempC),
	xTagTable::var("env.rh_pct", g_v.humidity),
	xTagTable::var("env.p_hpa", g_v.pressure),
	xTagTable::var("env.lps_t_c", g_v.lpsTempC),
	xTagTable::var("env.hts_ok", g_v.htsOk),
	xTagTable::var("env.lps_ok", g_v.lpsOk),
	xTagTable::var("time.known", g_v.timeKnown),
	xTagTable::var("time.utc_days", g_v.utcDays),
	xTagTable::var("time.utc", g_v.utcTime),
	xTagTable::var("time.syncs", g_v.timeSyncs),
	xTagTable::var("log.on", g_v.logOn),
	xTagTable::var("log.records", g_v.logRecords),
	xTagTable::var("log.waiting", g_v.logWaiting),
	xTagTable::var("log.failures", g_v.logFailures),
	xTagTable::var("log.deleted", g_v.logDeleted),
	xTagTable::var("log.free_kb", g_v.logFreeKb),
};
xTagTable g_tags(kTags, sizeof kTags / sizeof kTags[0]);
#endif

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
	log_printf("%s%lu commands, %lu errors, %lu timeouts, %lu resets, %lu relistens, %lu cleanups, READY rose %lu times, %lu transfers aborted",
	           prefix, static_cast<unsigned long>(s.commands), static_cast<unsigned long>(s.errors),
	           static_cast<unsigned long>(s.timeouts), static_cast<unsigned long>(s.restarts),
	           static_cast<unsigned long>(s.relistens), static_cast<unsigned long>(s.cleanups),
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

// The module's answers that say something went wrong or what a scan found, in
// the log as text: every ERROR with its command, each line of a scan's answers
// (at most kTapLines a scan), and I? and C0's. Non-printable bytes as \xNN.
const int kTapLines = 24;
int g_tapScanLines = 0;
bool g_tapInScan = false;
#if WIFI_SOCKET_TAP
const unsigned kTapSockLines = 60;   // then quiet, so the log isn't flooded
const unsigned kTapLast = 64;
unsigned g_tapSockLines = 0;
char g_tapLastPeer[kTapLast];
char g_tapLastMsg[kTapLast];
#endif

void tapText(const char* tag, const char* cmd, unsigned cmdLen, const char* p, unsigned n) {
	char line[84];
	unsigned k = 0;
	for (unsigned i = 0; i < n && k + 4 < sizeof line; ++i) {
		const unsigned char c = static_cast<unsigned char>(p[i]);
		if (c >= 0x20 && c < 0x7F) {
			line[k++] = static_cast<char>(c);
		} else {
			static const char hex[] = "0123456789ABCDEF";
			line[k++] = '\\';
			line[k++] = 'x';
			line[k++] = hex[c >> 4];
			line[k++] = hex[c & 15];
		}
	}
	line[k] = 0;
	// The same line again (a refused listen retried every 200 ms) is counted,
	// not logged, so it can't push out what came before it.
	static char last[128];
	static unsigned repeats = 0;
	char now[128];
	snprintf(now, sizeof now, "%s %.*s: %s%s", tag, static_cast<int>(cmdLen), cmd, line, k + 4 >= sizeof line ? "..." : "");
	if (strcmp(now, last) == 0) {
		// The summary repeats the line: the first one scrolls out of the
		// console's 32-line log long before 100 repeats.
		if (++repeats == 100) {
			log_printf("[wifi] (100 more) %s", now);
			repeats = 0;
		}
		return;
	}
	if (repeats > 0) log_printf("[wifi] (%u more) %s", repeats, last);
	repeats = 0;
	memcpy(last, now, sizeof last);
	log_printf("[wifi] %s", now);
}

// The last commands answered, printed with each reset: the board's module
// froze (READY low, no answer) about once a minute (2026-12-08), and what
// came before is the clue. Bodies only for the socket commands (P...): C?'s
// carries the passphrase, R0's the data.
struct RecentCmd {
	uint32_t ms;
	char     cmd[14];
	char     body[26];
	uint8_t  result;
};
constexpr unsigned kRecentCmds = 8;
RecentCmd g_recent[kRecentCmds];
unsigned g_recentNext = 0;

void keepPrintable(char* out, size_t cap, const char* p, size_t n) {
	size_t k = 0;
	for (size_t i = 0; i < n && k + 1 < cap; ++i) {
		const char c = p[i];
		out[k++] = (c >= ' ' && c <= '~') ? c : '.';
	}
	out[k] = 0;
}

void rememberCmd(const eswifi::Answer& a) {
	RecentCmd& r = g_recent[g_recentNext % kRecentCmds];
	++g_recentNext;
	r.ms = osKernelGetTickCount();
	keepPrintable(r.cmd, sizeof r.cmd, a.cmd, a.cmdLen);
	const bool socketCmd = a.cmdLen > 0 && a.cmd[0] == 'P';
	keepPrintable(r.body, sizeof r.body, a.body, socketCmd ? a.bodyLen : 0);
	r.result = a.result;
}

#if BRINGUP_LOG
// Each reset's report also goes to /log/wifiNNNN.txt on the flash (written by
// the bring-up thread: resetlog.h), so it outlives the console's 32 lines.
ResetLog *g_resetLog = nullptr;
#endif

// A report line: to the console's log and, with the data log, to the file.
void reportLine(const char* text) {
	log_printf("[wifi] %s", text);
#if BRINGUP_LOG
	if (g_resetLog != nullptr) g_resetLog->line(text);
#endif
}

void logRecentCmds() {
	const unsigned n = g_recentNext < kRecentCmds ? g_recentNext : kRecentCmds;
	for (unsigned i = g_recentNext - n; i != g_recentNext; ++i) {
		const RecentCmd& r = g_recent[i % kRecentCmds];
		char text[96];
		snprintf(text, sizeof text, "  before: %lu.%03lu %s %s %s", static_cast<unsigned long>(r.ms / 1000),
		         static_cast<unsigned long>(r.ms % 1000), r.cmd,
		         r.result == 0 ? "OK" : r.result == 1 ? "ERROR" : "-", r.body);
		reportLine(text);
	}
}

void wifiAnswerTap(void*, const eswifi::Answer& a) {
	rememberCmd(a);
	if (a.scan) {
		if (!g_tapInScan) { g_tapInScan = true; g_tapScanLines = 0; }
		const char* tag = a.result == 0 ? "scan OK" : a.result == 1 ? "scan ERROR" : "scan";
		const char* p = a.body;
		const char* end = a.body + a.bodyLen;
		bool any = false;
		while (p < end && g_tapScanLines < kTapLines) {
			const char* nl = p;
			while (nl < end && !(nl[0] == '\r' && nl + 1 < end && nl[1] == '\n')) ++nl;
			const bool prompt = nl - p == 2 && p[0] == '>' && p[1] == ' ';   // the "> " that ends an answer
			bool blank = true;   // the lone line feeds the module answers between networks
			for (const char* q = p; q < nl && blank; ++q) blank = *q == '\n' || *q == '\r' || *q == ' ';
			if (nl > p && !prompt && !blank) {
				tapText(tag, a.cmd, a.cmdLen, p, static_cast<unsigned>(nl - p));
				++g_tapScanLines;
				any = true;
			}
			p = nl + 2;
		}
		if (!any && a.result != 2 && g_tapScanLines < kTapLines) {   // OK or ERROR with nothing else
			tapText(tag, a.cmd, a.cmdLen, "", 0);
			++g_tapScanLines;
		}
		if (a.result != 2) g_tapInScan = false;   // OK or ERROR ends a scan
		return;
	}
	if (a.result == 1) { tapText("ERROR", a.cmd, a.cmdLen, a.body, a.bodyLen); return; }
#if WIFI_SOCKET_TAP
	// The socket commands' answers (P0..P8; P? and MR only when the answer
	// changes, since they are polled): to see what the module says while a
	// server listens. None of them carries the passphrase.
	if (a.cmdLen >= 2 && (a.cmd[0] == 'P' || (a.cmd[0] == 'M' && a.cmd[1] == 'R')) && g_tapSockLines < kTapSockLines) {
		const bool polled = a.cmd[1] == '?' || a.cmd[1] == 'R';
		char *last = a.cmd[1] == '?' ? g_tapLastPeer : g_tapLastMsg;
		const unsigned n = a.bodyLen < kTapLast - 1 ? a.bodyLen : kTapLast - 1;
		if (polled && strlen(last) == n && memcmp(last, a.body, n) == 0) return;
		if (polled) { memcpy(last, a.body, n); last[n] = 0; }
		tapText(a.result == 0 ? "sock OK" : "sock", a.cmd, a.cmdLen, a.body, a.bodyLen);
		++g_tapSockLines;
		return;
	}
#endif
	// The module's firmware and the join's answer (the SSID and the address;
	// C? isn't logged: it carries the passphrase).
	const bool info = a.cmdLen == 2 && ((a.cmd[0] == 'I' && a.cmd[1] == '?') || (a.cmd[0] == 'C' && a.cmd[1] == '0'));
	if (info && a.result == 0) tapText("answer", a.cmd, a.cmdLen, a.body, a.bodyLen);
}

// A command the module didn't finish (it is reset): which, and where it
// stuck. Not counted against the tap's lines: there are few.
void wifiFaultTap(void*, const eswifi::Fault& f) {
	char cmd[24];
	const unsigned n = f.cmdLen < sizeof cmd - 1 ? f.cmdLen : sizeof cmd - 1;
	memcpy(cmd, f.cmd, n);
	cmd[n] = 0;
	for (unsigned i = 0; i < n; ++i) if (cmd[i] < ' ' || cmd[i] > '~') cmd[i] = '.';
	if (!f.reset) {
		log_printf("[wifi] slow: %s answered after %lu ms", n ? cmd : "(the prompt)", static_cast<unsigned long>(f.ms));
		return;
	}
#if BRINGUP_LOG
	if (g_resetLog != nullptr) {
		g_resetLog->begin();
		char when[48];
		const uint32_t up = osKernelGetTickCount();
		uint32_t utc = 0;
		char head[96];
		if (clock_utc(&utc) && httpdate::format(utc, when, sizeof when)) {
			snprintf(head, sizeof head, "%s, up %lu.%03lu s:", when, static_cast<unsigned long>(up / 1000),
			         static_cast<unsigned long>(up % 1000));
		} else {
			snprintf(head, sizeof head, "(no time), up %lu.%03lu s:", static_cast<unsigned long>(up / 1000),
			         static_cast<unsigned long>(up % 1000));
		}
		g_resetLog->line(head);
	}
#endif
	logRecentCmds();
	// READY high with no rise since the command: an edge missed, not a busy module.
	char text[128];
	snprintf(text, sizeof text, "reset: %s %s at %s after %lu ms (READY %s, rose %lu)", n ? cmd : "(the prompt)",
	         f.timeout ? "timed out" : "failed", f.step, static_cast<unsigned long>(f.ms),
	         f.ready ? "high" : "low", static_cast<unsigned long>(f.rises));
	reportLine(text);
#if BRINGUP_LOG
	if (g_resetLog != nullptr) {
		g_resetLog->line("");
		g_resetLog->end();
	}
#endif
}

void wifiStart() {
	static const Stm32EsWifiPins pins = {
		WIFI_CS_GPIO_Port, WIFI_CS_Pin,
		WIFI_RST_GPIO_Port, WIFI_RST_Pin,
		WIFI_WAKE_GPIO_Port, WIFI_WAKE_Pin,
		WIFI_READY_GPIO_Port, WIFI_READY_Pin,
		WIFI_WAKE_HIGH != 0,
	};
	RAM2_BSS static Stm32EsWifiSpiBus bus(&hspi3, pins);
	eswifi::Param param;
	param.answerTap = wifiAnswerTap;     // errors and scan answers in the log
	param.faultTap = wifiFaultTap;       // each reset: the command and where it stuck
	// The board's module left P? unanswered past 2 s about once a minute
	// (2026-12-08), and each reset dropped every connection. ST waits far
	// longer (es_wifi_conf_template.h: ES_WIFI_TIMEOUT 0xFFFF ms).
	param.cmdTimeoutMs = WIFI_CMD_TIMEOUT_MS;
	param.slowAnswerMs = 1000;           // logged as "[wifi] slow: ..."
	RAM2_BSS static eswifi::Ism43362 chip(param, bus);
	xNetInterface::Config cfg;
	cfg.maxSockets = eswifi::kSockets;   // the echo clients and one spare
	cfg.rxBufBytes = 1460;               // one R0's worth
	cfg.ntpIntervalMs = 0;               // the module gives no time
	RAM2_BSS static xWifi wifi(chip, cfg);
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

#if BRINGUP_LITTLEFS
	wifisetup_attach(wifi, chip);   // its thread joins the stored network (or WIFI_SSID)
#else
	if (WIFI_SSID[0] == 0 || strcmp(WIFI_SSID, "your-ssid") == 0) {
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
	// The RSSI comes from CR, polled every linkPollMs once joined: on the stats line.
	log_printf("[wifi] joined in %lu ms", static_cast<unsigned long>(osKernelGetTickCount() - t0));

#endif
}

// Steps 3 and 4, once: the link is up and has an address.
void netStart() {
	xWifi &wifi = *g_wifi;
	logAddress(wifi.address());
	IpAddress ip;
	char a[16];
	const uint32_t t0 = osKernelGetTickCount();
	if (wifi.resolve("pool.ntp.org", ip, 12000)) {
		log_printf("[wifi] DNS: pool.ntp.org is %s (%lu ms)", ip.format(a),
		           static_cast<unsigned long>(osKernelGetTickCount() - t0));
	} else {
		log_printf("[wifi] DNS: no answer for pool.ntp.org (the module's D0). Its DNS server: %s.",
		           wifi.address().dns.format(a));
	}

	clock_sync_start(wifi);

#if BRINGUP_AWS
#if defined(AWS_NO_THING)
	log_printf("[aws] no thing to connect as: copy Core/Inc/aws_secrets.h.example to aws_secrets.h and fill it in "
	           "from the AWS IoT console, then rebuild.");
#else
	aws_start(wifi);
#endif
#else
#if WIFI_ECHO_CLIENTS > 0
	services_start(wifi, "wifi", g_stats, SERVICE_ECHO, WIFI_ECHO_CLIENTS);
	log_printf("[wifi] services: echo :7, %u clients at once", static_cast<unsigned>(WIFI_ECHO_CLIENTS));
#else
	log_printf("[wifi] services: echo off (WIFI_ECHO_CLIENTS 0)");
#endif
#if BRINGUP_WEB
	WebConfig wc;
	wc.clients = WEB_CLIENTS;
	wc.port = WEB_PORT;
	wc.requestsPerConnection = WEB_REQUESTS_PER_CONNECTION;
#if BRINGUP_LOG
	if (datalog_values().on) wc.logs = flash_files();   // /logs, /api/logs
#endif
	if (web_start(wifi, g_tags, flash_files(), wc)) {
		const WebInstall in = web_install_result();
		log_printf("[web] HMI on http://%s:%u/ (-> %s), %u clients at once", ipStr(wifi.address().ip, a),
		           static_cast<unsigned>(wc.port), wc.home, static_cast<unsigned>(wc.clients));
		log_printf("[web] pages: %u on the flash already, %u written, %u from the firmware", in.same, in.written,
		           flash_files() == nullptr ? static_cast<unsigned>(wc.pageCount) : in.failed);
		if (wc.logs != nullptr) {
			log_printf("[web] the data log: http://%s:%u/logs", ipStr(wifi.address().ip, a),
			           static_cast<unsigned>(wc.port));
		}
	}
#endif
#endif
}

#if BRINGUP_WEB
void updateValues(uint32_t upMs) {
	const uint32_t s = upMs / 1000;
	g_v.days = s / 86400;
	g_v.time = s % 86400;
	g_v.heap = static_cast<uint32_t>(xPortGetFreeHeapSize());
	g_v.heapMin = static_cast<uint32_t>(xPortGetMinimumEverFreeHeapSize());
	const FlashValues f = flash_values();
	g_v.flashOk = f.ok;
	g_v.boots = f.boots;
	g_v.usedKb = f.usedKb;
	g_v.flashOps = f.operations;
	g_v.flashFails = f.failures;
	if (g_chip != nullptr && g_wifi != nullptr) {
		const eswifi::Stats w = g_chip->stats();
		g_v.link = g_wifi->linkUp();
		g_v.rssi = g_chip->rssi();
		g_v.joins = w.joins;
		g_v.lost = w.linkLosses;
		g_v.rxKb = w.rxBytes / 1024;
		g_v.txKb = w.txBytes / 1024;
	}
	const xHttpServer::Stats h = web_stats();
	g_v.requests = h.requests;
	g_v.errors = h.errors;
	g_v.active = h.active;
	g_v.echoConns = g_stats.connections;
	const SensorValues e = sensors_values();
	g_v.tempC = e.tempC;
	g_v.humidity = e.humidityPct;
	g_v.pressure = e.pressureHpa;
	g_v.lpsTempC = e.lpsTempC;
	g_v.htsOk = e.htsOk;
	g_v.lpsOk = e.lpsOk;
	uint32_t utc = 0;
	g_v.timeKnown = clock_utc(&utc);
	g_v.utcDays = utc / 86400;
	g_v.utcTime = utc % 86400;
	g_v.timeSyncs = clock_values().syncs;
	const DatalogValues l = datalog_values();
	g_v.logOn = l.on;
	g_v.logRecords = l.records;
	g_v.logWaiting = l.waiting;
	g_v.logFailures = l.failures;
	g_v.logDeleted = l.deleted;
	g_v.logFreeKb = l.freeKb;
}
#endif


void statsLine(uint32_t upMs) {
	log_printf("[stats] up %lu s, heap free %u (lowest %u), this thread's stack %lu B never used",
	           static_cast<unsigned long>(upMs / 1000), static_cast<unsigned>(xPortGetFreeHeapSize()),
	           static_cast<unsigned>(xPortGetMinimumEverFreeHeapSize()),
	           static_cast<unsigned long>(osThreadGetStackSpace(osThreadGetId())));
	flash_stats();
	clock_stats();
	sensors_stats();
	datalog_stats();
	if (g_chip == nullptr || g_wifi == nullptr) return;
	const eswifi::Stats s = g_chip->stats();
	char ip[16];
	log_printf("[stats] wifi: link %s, %s, rssi %d, joins %lu, links lost %lu, rx %lu B, tx %lu B, %lu connections",
	           g_wifi->linkUp() ? "up" : "DOWN", ipStr(g_wifi->address().ip, ip), g_chip->rssi(),
	           static_cast<unsigned long>(s.joins), static_cast<unsigned long>(s.linkLosses),
	           static_cast<unsigned long>(s.rxBytes), static_cast<unsigned long>(s.txBytes),
	           static_cast<unsigned long>(g_stats.connections));
	logChipStats("[stats] wifi: ");
#if BRINGUP_LOG
	if (g_resetLog != nullptr) {
		const ResetLog::Stats r = g_resetLog->stats();
		char name[ResetLog::kNameBytes];
		g_resetLog->fileName(name);
		log_printf("[stats] wifi: %lu reset reports kept%s%s, %lu dropped, %lu failed", static_cast<unsigned long>(r.written),
		           name[0] ? " in /log/" : "", name, static_cast<unsigned long>(r.dropped),
		           static_cast<unsigned long>(r.failures));
	}
#endif
#if BRINGUP_AWS
	aws_stats();
	return;
#endif
#if BRINGUP_WEB
	const xHttpServer::Stats h = web_stats();
	// Short: the console's log keeps 100 characters a line.
	log_printf("[stats] web: %lu conn, %lu req, %lu err, %lu timeouts, %lu no thread, %u now, %lu listens ended",
	           static_cast<unsigned long>(h.accepted), static_cast<unsigned long>(h.requests),
	           static_cast<unsigned long>(h.errors), static_cast<unsigned long>(h.timeouts),
	           static_cast<unsigned long>(h.spawnFailures), static_cast<unsigned>(h.active),
	           static_cast<unsigned long>(h.listenEnded));
#endif
	log_printf("[stats] wifi: stack used, most: client threads %lu of %lu B, listeners %lu of %lu B",
	           static_cast<unsigned long>(g_stats.clientStackPeak.load()), static_cast<unsigned long>(SERVICE_CLIENT_STACK),
	           static_cast<unsigned long>(g_stats.listenerStackPeak.load()), static_cast<unsigned long>(SERVICE_LISTENER_STACK));
}

void bringupThread(void *) {
	log_printf("%s", "");
	log_printf("=== iNetTransport bring-up: B-L475E-IOT01A QSPI flash + Wi-Fi (ISM43362)%s ===",
	           BRINGUP_AWS ? " + AWS IoT" : BRINGUP_WEB ? " + web HMI" : "");
	log_printf("SYSCLK %lu MHz, LSE %s, reset cause: %s", static_cast<unsigned long>(HAL_RCC_GetSysClockFreq() / 1000000),
	           board_lse_ok() ? "running (MSI trimmed)" : "not running (MSI untrimmed)", board_reset_cause());

	flash_start();
	wifisetup_init();   // the stored network (needs the flash)
#if BRINGUP_SHELL
	console_start(g_tags);   // the shell on USART1: the log goes to its ring from here
#endif
	clock_start();
	sensors_start();
	datalog_start();
#if BRINGUP_LOG
	if (flash_files() != nullptr) {
		static ResetLog resetLog(flash_files(), "/log");
		g_resetLog = &resetLog;
	}
#endif
	wifiStart();

	// Heartbeat on LED2, statistics every STATS_PERIOD_MS.
	const uint32_t t0 = osKernelGetTickCount();
	uint32_t lastStats = t0;
	for (;;) {
		osDelay(500);
		HAL_GPIO_TogglePin(LED_GPIO_Port, LED_Pin);
		const uint32_t now = osKernelGetTickCount();
		static bool netStarted = false;
		if (!netStarted && g_wifi != nullptr && g_wifi->linkUp() && g_wifi->hasAddress()) {
			netStarted = true;
			netStart();
		}
#if BRINGUP_WEB
		updateValues(now - t0);
#endif
		datalog_poll(now, g_chip != nullptr && g_wifi != nullptr && g_wifi->linkUp() ? g_chip->rssi() : 0);
#if BRINGUP_LOG
		if (g_resetLog != nullptr && g_resetLog->poll() && g_resetLog->stats().written == 1) {
			char name[ResetLog::kNameBytes];
			g_resetLog->fileName(name);
			log_printf("[wifi] reset reports are kept in /log/%s (on the web: /log/%s)", name, name);
		}
#endif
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
