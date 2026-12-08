/*
 * aws.cpp — the AWS build's last step (BRINGUP_AWS): AWS IoT Core over MQTT
 * on mutual TLS, port 8883, through the ISM43362's plain TCP socket.
 *
 *   xMqttClient   (iNetTransport/hw/freertos: the session, reconnects, QoS 1)
 *     -> MbedTlsClient (iNetTransport/tls: mbedTLS 3.6, the thing's certificate)
 *     -> xClient on xWifi -> eswifi::Ism43362
 *
 * The thing publishes its status to dt/<thing>/status every AWS_PUBLISH_MS
 * (QoS 1) and logs whatever comes on cmd/<thing>/#. Credentials:
 * Core/Inc/aws_secrets.h (git-ignored; aws_secrets.h.example says what goes
 * in it); the authorities: Core/Inc/aws_root_ca.h.
 *
 * There is no clock (the module gives no time), so the certificates' dates
 * aren't checked: the chain, the signatures and the endpoint's name are.
 */

#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "task.h"
#include "mbedtls/platform.h"
#include "mbedtls/x509.h"
#include "board.h"
#include "config.h"
#include "log.h"
#include "aws.h"
#include "aws_root_ca.h"
#include "MbedTlsClient.h"
#include "xMqttClient.h"

namespace {

MbedTlsClient *g_tls = nullptr;
xMqttClient *g_mqtt = nullptr;
osThreadId_t g_mqttThread = nullptr;
char g_statusTopic[96];
char g_cmdFilter[96];
uint32_t g_seq = 0;

// mbedTLS's heap is FreeRTOS's: a connection's record buffers (about 25 KB)
// are taken at the handshake and given back when it closes. A request that
// can't fit is refused here, so mbedTLS fails the handshake (and the MQTT
// thread tries again later) instead of pvPortMalloc() calling the
// malloc-failed hook, which stops the board. heap_5 puts an 8 byte header
// on each block and rounds to 8. (Another thread allocating between the
// look and the malloc can still end in the hook: rare, not ruled out.)
void *tlsCalloc(size_t n, size_t size) {
	if (size != 0 && n > static_cast<size_t>(-1) / size) return nullptr;
	HeapStats_t hs;
	vPortGetHeapStats(&hs);
	if (((n * size + 8 + 7) & ~static_cast<size_t>(7)) > hs.xSizeOfLargestFreeBlockInBytes) return nullptr;
	void *p = pvPortMalloc(n * size);
	if (p != nullptr) memset(p, 0, n * size);
	return p;
}

void mqttThread(void *arg) {
	static_cast<xMqttClient *>(arg)->run();
}

// A message on cmd/<thing>/#: logged (the MQTT thread; never waits).
bool onMessage(const MqttMessage &m, void *) {
	const size_t n = m.len < 80 ? m.len : 80;
	char text[81];
	for (size_t i = 0; i < n; ++i) {
		const char c = static_cast<char>(m.payload[i]);
		text[i] = (c >= 32 && c < 127) ? c : '.';
	}
	text[n] = 0;
	log_printf("[aws] %s (%u B, QoS %u): %s%s", m.topic, static_cast<unsigned>(m.len), m.qos, text,
	           m.len > n ? "..." : "");
	return true;
}

// Why the last handshake failed, in words.
void logTlsFailure() {
	const int e = g_tls->error();
	const uint32_t f = g_tls->verifyFlags();
	log_printf("[aws] TLS handshake failed: mbedTLS -0x%04X, certificate flags 0x%lX", -e, static_cast<unsigned long>(f));
	if (f & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
		log_printf("[aws]   the endpoint's certificate doesn't chain to aws_root_ca.h (a proxy? the wrong endpoint?)");
	if (f & MBEDTLS_X509_BADCERT_CN_MISMATCH)
		log_printf("[aws]   the certificate isn't for " AWS_ENDPOINT " (AWS_ENDPOINT: Settings -> Device data endpoint)");
	if (e == MBEDTLS_ERR_SSL_FATAL_ALERT_MESSAGE)
		log_printf("[aws]   AWS refused us: the thing's certificate isn't registered, active, or from a known CA");
	if (e == MBEDTLS_ERR_SSL_ALLOC_FAILED)
		log_printf("[aws]   out of FreeRTOS heap (free %u)", static_cast<unsigned>(xPortGetFreeHeapSize()));
	if (e == MBEDTLS_ERR_SSL_TIMEOUT)
		log_printf("[aws]   no answer from the endpoint in time");
}

// The publishing side: connects are reported, the status sent each period.
void awsThread(void *) {
	uint32_t failuresSeen = 0, connectsSeen = 0;
	uint32_t lastPublish = osKernelGetTickCount() - AWS_PUBLISH_MS;
	const uint32_t t0 = osKernelGetTickCount();
	for (;;) {
		const bool up = g_mqtt->waitConnected(1000);
		const xMqttClient::Stats st = g_mqtt->stats();
		if (st.tlsFailures != failuresSeen) {
			failuresSeen = st.tlsFailures;
			// Read while the MQTT thread may be starting the next attempt
			// (after its backoff, 1 s at least): good enough for a log.
			logTlsFailure();
		}
		if (st.connects != connectsSeen) {
			connectsSeen = st.connects;
			log_printf("[aws] connected to " AWS_ENDPOINT " as \"" AWS_THING_NAME "\" (%lu ms since start, "
			           "connection %lu, ALPN %s), heap free %u (lowest %u)",
			           static_cast<unsigned long>(osKernelGetTickCount() - t0), static_cast<unsigned long>(st.connects),
			           g_tls->alpn() ? g_tls->alpn() : "none", static_cast<unsigned>(xPortGetFreeHeapSize()),
			           static_cast<unsigned>(xPortGetMinimumEverFreeHeapSize()));
		}
		if (!up) continue;
		const uint32_t now = osKernelGetTickCount();
		if (now - lastPublish < AWS_PUBLISH_MS) continue;
		lastPublish += AWS_PUBLISH_MS;
		if (now - lastPublish >= AWS_PUBLISH_MS) lastPublish = now;   // fell behind: no burst

		char body[160];
		const int n = snprintf(body, sizeof body,
		                       "{\"seq\":%lu,\"uptime_s\":%lu,\"rssi_dbm\":%d,\"heap_free\":%u,\"heap_lowest\":%u}",
		                       static_cast<unsigned long>(++g_seq), static_cast<unsigned long>((now - t0) / 1000),
		                       aws_rssi(), static_cast<unsigned>(xPortGetFreeHeapSize()),
		                       static_cast<unsigned>(xPortGetMinimumEverFreeHeapSize()));
		const uint32_t ts = osKernelGetTickCount();
		const bool ok = g_mqtt->publish(g_statusTopic, body, static_cast<size_t>(n), 1, false, 5000);
		log_printf("[aws] %s %s: %s (%lu ms)", ok ? "published" : "NOT acknowledged", g_statusTopic, body,
		           static_cast<unsigned long>(osKernelGetTickCount() - ts));
	}
}

} // namespace

bool aws_start(xNetInterface &net) {
	if (!board_rng_init()) {
		log_printf("[aws] the RNG didn't start (its clock: PLL Q): no TLS without entropy");
		return false;
	}
	mbedtls_platform_set_calloc_free(tlsCalloc, vPortFree);

	snprintf(g_statusTopic, sizeof g_statusTopic, "dt/%s/status", AWS_THING_NAME);
	snprintf(g_cmdFilter, sizeof g_cmdFilter, "cmd/%s/#", AWS_THING_NAME);

	MbedTlsClient::Config t;
	t.caPem = awsRootCaPem;
	t.serverName = AWS_ENDPOINT;
	t.certPem = AWS_DEVICE_CERT;
	t.keyPem = AWS_DEVICE_KEY;
	static MbedTlsClient tls(t);
	const uint32_t tp = osKernelGetTickCount();
	if (!tls.begin()) {
		log_printf("[aws] the certificates or the key in aws_secrets.h didn't parse: mbedTLS -0x%04X", -tls.error());
		return false;
	}
	g_tls = &tls;
	log_printf("[aws] certificates and key parsed (%lu ms), heap free %u",
	           static_cast<unsigned long>(osKernelGetTickCount() - tp), static_cast<unsigned>(xPortGetFreeHeapSize()));

	xMqttClient::Config c;
	c.host = AWS_ENDPOINT;
	c.port = 8883;
	c.session.clientId = AWS_THING_NAME;
	c.session.keepAliveSec = 60;   // AWS allows 30..1200 s (general knowledge)
	c.session.cleanSession = true;
	c.maxPacket = 1024;
	c.inFlightBytes = 1024;
	c.inboxBytes = 512;
	c.connectTimeoutMs = 15000;
	c.reconnectMinMs = 2000;
	c.reconnectMaxMs = 60000;
	c.tls = &tls;
	c.tlsHandshakeMs = 15000;
	static xMqttClient mqtt(net, c);
	mqtt.setCallback(onMessage, nullptr);
	if (!mqtt.begin()) {
		log_printf("[aws] xMqttClient::begin() failed: FreeRTOS heap too small");
		return false;
	}
	g_mqtt = &mqtt;
	mqtt.subscribe(g_cmdFilter, 1, 0);   // kept, and made once connected

	// The handshake runs on the MQTT thread: RSA and ECC need the stack.
	osThreadAttr_t a = {};
	a.name = "mqtt";
	a.stack_size = AWS_MQTT_STACK;
	a.priority = osPriorityNormal;
	g_mqttThread = osThreadNew(mqttThread, &mqtt, &a);
	if (g_mqttThread == nullptr) {
		log_printf("[aws] no heap for the MQTT thread's %u B stack", static_cast<unsigned>(AWS_MQTT_STACK));
		return false;
	}
	osThreadAttr_t b = {};
	b.name = "aws";
	b.stack_size = 1536;
	b.priority = osPriorityBelowNormal;
	osThreadNew(awsThread, nullptr, &b);
	log_printf("[aws] connecting to " AWS_ENDPOINT ":8883 as \"" AWS_THING_NAME "\"; publishing %s every %u s, "
	           "listening on %s", g_statusTopic, static_cast<unsigned>(AWS_PUBLISH_MS / 1000), g_cmdFilter);
	return true;
}

void aws_stats() {
	if (g_mqtt == nullptr) return;
	const xMqttClient::Stats s = g_mqtt->stats();
	log_printf("[stats] aws: %s, connects %lu, drops %lu, TLS failures %lu (handshakes %lu), published %lu, "
	           "received %lu, mqtt stack free %lu B",
	           g_mqtt->connected() ? "connected" : "NOT connected", static_cast<unsigned long>(s.connects),
	           static_cast<unsigned long>(s.disconnects), static_cast<unsigned long>(s.tlsFailures),
	           static_cast<unsigned long>(g_tls->handshakes()), static_cast<unsigned long>(s.published),
	           static_cast<unsigned long>(s.received), static_cast<unsigned long>(osThreadGetStackSpace(g_mqttThread)));
}
