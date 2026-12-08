/*
 * clock.cpp — the bring-up's time of day. The ISM43362 has no SNTP command
 * (none was found), so the time comes from the Date header of an HTTP answer
 * (RFC 9110: an origin server with a clock sends one): a GET of TIME_URL
 * over plain HTTP through xHttpClient, the header read by httpdate::parse().
 * It sets the RTC (on the LSE), which keeps the time through a reset;
 * board_rtc_set() says the RTC was set since it last lost power.
 *
 * Good to about a second: the header has whole seconds (truncated, general
 * knowledge of servers) and the request's time isn't taken off. Nothing
 * checks the answer is genuine (plain HTTP): a dated log, not a security
 * clock. A date before TIME_MIN_UTC is refused.
 */
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "clock.h"
#include "config.h"
#include "log.h"
#include "HttpDate.h"
#include "xHttpClient.h"
#include "ram2.h"

namespace {

osMutexId_t g_rtcLock = nullptr;
ClockValues g_v = {};

bool rtcRead(uint32_t *utc) {
	if (g_rtcLock == nullptr || osMutexAcquire(g_rtcLock, 100) != osOK) return false;
	const bool ok = board_rtc_set() && board_rtc_read(utc);
	osMutexRelease(g_rtcLock);
	return ok;
}

bool rtcWrite(uint32_t utc, uint32_t *before, bool *hadBefore) {
	if (g_rtcLock == nullptr || osMutexAcquire(g_rtcLock, 100) != osOK) return false;
	*hadBefore = board_rtc_set() && board_rtc_read(before);
	const bool ok = board_rtc_write(utc);
	osMutexRelease(g_rtcLock);
	return ok;
}

struct DateSeen {
	bool found;
	bool parsed;
	uint32_t utc;
	char text[40];
};

void onHeader(const char *name, const char *value, void *ctx) {
	DateSeen &d = *static_cast<DateSeen *>(ctx);
	if (strcasecmp(name, "Date") != 0 || d.found) return;
	d.found = true;
	strncpy(d.text, value, sizeof d.text - 1);
	d.text[sizeof d.text - 1] = '\0';
	d.parsed = httpdate::parse(value, d.utc);
}

// One GET of TIME_URL; true with the time its Date header gave.
bool fetch(xHttpClient &client, uint32_t *utc, uint32_t *ms) {
	DateSeen seen = {};
	uint8_t body[64];   // the body isn't wanted: cut short
	xHttpClient::Request req;
	req.url = TIME_URL;
	req.response = body;
	req.responseCap = sizeof body;
	req.onHeader = onHeader;
	req.ctx = &seen;
	xHttpClient::Response res;
	const uint32_t t0 = osKernelGetTickCount();
	const uint16_t status = client.request(req, res, 15000);
	*ms = osKernelGetTickCount() - t0;
	client.close();   // no connection kept between syncs: the module has four sockets
	if (status == 0) {
		log_printf("[time] GET %s failed (error %u, %lu ms)", TIME_URL, static_cast<unsigned>(client.error()),
		           static_cast<unsigned long>(*ms));
		return false;
	}
	if (!seen.found) {
		log_printf("[time] %s answered %u without a Date header", TIME_URL, static_cast<unsigned>(status));
		return false;
	}
	if (!seen.parsed || seen.utc < TIME_MIN_UTC) {
		log_printf("[time] %s's Date \"%s\" refused", TIME_URL, seen.text);
		return false;
	}
	*utc = seen.utc;
	return true;
}

void syncThread(void *arg) {
	xNetInterface &net = *static_cast<xNetInterface *>(arg);
	xHttpClient::Config cfg;
	cfg.keepAlive = false;
	RAM2_BSS static xHttpClient client(net, cfg);
	for (;;) {
		uint32_t wait = g_v.syncs == 0 ? TIME_RETRY_MS : TIME_SYNC_MS;
		if (net.linkUp()) {
			uint32_t utc = 0, ms = 0;
			if (fetch(client, &utc, &ms)) {
				uint32_t before = 0;
				bool had = false;
				if (rtcWrite(utc, &before, &had)) {
					const int32_t step = had ? static_cast<int32_t>(utc - before) : 0;
					g_v.lastStepS = step;
					g_v.lastSync = utc;
					g_v.known = true;
					++g_v.syncs;
					char when[30];
					httpdate::format(utc, when, sizeof when);
					if (had) {
						log_printf("[time] RTC set from %s: %s (moved %ld s; %lu ms)", TIME_URL, when,
						           static_cast<long>(step), static_cast<unsigned long>(ms));
					} else {
						log_printf("[time] RTC set from %s: %s (%lu ms)", TIME_URL, when, static_cast<unsigned long>(ms));
					}
					wait = TIME_SYNC_MS;
				} else {
					++g_v.failures;
					log_printf("[time] the RTC refused the time (not running, or outside 2000..2099)");
				}
			} else {
				++g_v.failures;
			}
		}
		osDelay(wait);
	}
}

} // namespace

void clock_start() {
	g_rtcLock = osMutexNew(nullptr);
	if (g_rtcLock == nullptr || !board_rtc_init()) {
		log_printf("[time] the RTC didn't start: no time on the log");
		return;
	}
	g_v.lse = board_lse_ok() != 0;
	uint32_t utc = 0;
	if (rtcRead(&utc)) {
		char when[30];
		httpdate::format(utc, when, sizeof when);
		g_v.known = true;
		log_printf("[time] RTC on the %s, kept through the reset: %s", g_v.lse ? "LSE" : "LSI (about 1 %)", when);
	} else {
		log_printf("[time] RTC on the %s, not set: the time comes from %s once the network is up",
		           g_v.lse ? "LSE" : "LSI (about 1 %)", TIME_URL);
	}
}

void clock_sync_start(xNetInterface &net) {
	if (!board_rtc_ok()) return;
	osThreadAttr_t a = {};
	a.name = "time";
	a.stack_size = 2048;   // xHttpClient's request: the URL, the head, its lexer
	a.priority = osPriorityBelowNormal;
	if (osThreadNew(syncThread, &net, &a) == nullptr) log_printf("[time] no thread (FreeRTOS heap)");
}

bool clock_utc(uint32_t *utc) {
	return g_v.known && rtcRead(utc);
}

ClockValues clock_values() {
	return g_v;
}

void clock_stats() {
	uint32_t utc = 0;
	char when[30] = "unknown";
	if (clock_utc(&utc)) httpdate::format(utc, when, sizeof when);
	log_printf("[stats] time: %s, %lu syncs, %lu failed, last moved %ld s", when, static_cast<unsigned long>(g_v.syncs),
	           static_cast<unsigned long>(g_v.failures), static_cast<long>(g_v.lastStepS));
}
