/*
 * Ism43362Ref_test.cpp
 *
 * ST's own eS-WiFi driver (es_wifi.c, STM32CubeL4's B-L475E-IOT01A WiFi
 * examples, ISM43362_REF_DIR) against the simulated module the driver's
 * test uses (test/sim/SimIsm43362.h): what the simulator answers is what
 * ST's code expects. ST's SPI layer (es_wifi_io.c) is stood in for by
 * blocking functions that do what it does: wait for READY, keep
 * chip-select low from a command through S3's data (its SendData returns
 * with chip-select low), read 16-bit words while READY is high, give up at
 * ES_WIFI_DATA_SIZE bytes. Built by CMake with ISM43362_REF_DIR set.
 */

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
extern "C" {
#include "es_wifi.h"
}
#include "SimIsm43362.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

static SimIsm43362 g_sim;
static uint32_t g_now = 1000;
static std::vector<uint8_t> g_window;   // chip-select low: bytes not yet ended
static bool g_csLow = false;

static void advance(uint32_t ms) {
	for (uint32_t i = 0; i < ms; ++i) g_sim.tick(++g_now);
}
static bool waitFor(bool (*cond)(), uint32_t ms) {
	for (uint32_t i = 0; i < ms; ++i) {
		if (cond()) return true;
		advance(1);
	}
	return cond();
}
static bool ready() { return g_sim.esReady(); }
static bool idleBus() { return !g_sim.esBusy(); }

extern "C" uint32_t HAL_GetTick(void) { return g_now; }

// Chip-select high: the window's bytes go to the module.
static bool endWindow() {
	if (!g_csLow) return true;
	g_csLow = false;
	if (g_window.empty()) return true;
	if (!g_sim.esBeginWrite(g_window.data(), static_cast<uint16_t>(g_window.size()))) return false;
	g_window.clear();
	return waitFor(idleBus, 10) && !g_sim.esFailed();
}

// SPI_WIFI_ResetModule: reset, then the prompt "\x15\x15\r\n> ".
static int8_t refInit(uint16_t) {
	g_sim.esReset(true);
	advance(10);
	g_sim.esReset(false);
	advance(500);
	if (!waitFor(ready, 2000)) return -1;
	uint8_t p[64];
	if (!g_sim.esBeginRead(p, sizeof p) || !waitFor(idleBus, 10)) return -1;
	const uint16_t n = g_sim.esReadLength();
	if (n < 6) return -1;
	return (p[0] == 0x15 && p[1] == 0x15 && p[2] == '\r' && p[3] == '\n' && p[4] == '>' && p[5] == ' ') ? 0 : -1;
}
static int8_t refDeInit(void) { return 0; }
static void refDelay(uint32_t ms) { advance(ms); }

static uint32_t g_rises = 0;
static bool answered() { return g_sim.esReadyRises() != g_rises && g_sim.esReady(); }

// SPI_WIFI_SendData: READY high, chip-select low, the bytes (an odd one
// padded with '\n'); chip-select left low.
static int16_t refSend(const uint8_t* d, uint16_t len, uint32_t timeout) {
	if (!g_csLow && !waitFor(ready, timeout > 5000 ? 5000 : timeout)) return -1;
	g_csLow = true;
	g_window.insert(g_window.end(), d, d + len);
	if (len & 1) g_window.push_back('\n');
	return static_cast<int16_t>(len);
}

// SPI_WIFI_ReceiveData: chip-select high, wait for READY's rising edge,
// read while READY is high.
static int16_t refReceive(uint8_t* buf, uint16_t len, uint32_t timeout) {
	g_rises = g_sim.esReadyRises();
	if (!endWindow()) return -1;
	if (!waitFor(answered, timeout > 60000 ? 60000 : timeout)) return -1;   // ES_WIFI_ERROR_WAITING_DRDY_FALLING
	const uint16_t max = (len && len < ES_WIFI_DATA_SIZE) ? len : ES_WIFI_DATA_SIZE;
	if (!g_sim.esBeginRead(buf, max) || !waitFor(idleBus, 10) || g_sim.esFailed()) return -1;
	if (g_sim.esReadTruncated() || g_sim.esReadLength() >= ES_WIFI_DATA_SIZE) return -4;   // ES_WIFI_ERROR_STUFFING_FOREVER
	return static_cast<int16_t>(g_sim.esReadLength());
}

static ES_WIFIObject_t g_obj;

static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
	std::vector<uint8_t> v(n);
	for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 5 + (i >> 8));
	return v;
}

int main() {
	g_sim.aps.push_back({"home", "correct horse", true});
	g_sim.dnsTable["example.com"] = IpAddress(93, 184, 216, 34);
	g_sim.servers.push_back({IpAddress(10, 0, 0, 7), 7, true, {}});

	std::printf("ST's es_wifi.c against SimIsm43362\n");
	check(ES_WIFI_RegisterBusIO(&g_obj, refInit, refDeInit, refDelay, refSend, refReceive) == ES_WIFI_STATUS_OK, "RegisterBusIO");
	check(ES_WIFI_Init(&g_obj) == ES_WIFI_STATUS_OK, "Init (reset, prompt, I?)");
	check(std::strcmp(reinterpret_cast<char*>(g_obj.Product_ID), "ISM43362-M3G-L44-SPI") == 0, "product ID parsed");
	check(std::strcmp(reinterpret_cast<char*>(g_obj.FW_Rev), "C3.5.2.5.STM") == 0, "firmware parsed");
	check(std::strcmp(reinterpret_cast<char*>(g_obj.Product_Name), "Inventek eS-WiFi") == 0, "name parsed");
	uint8_t mac[6] = {0};
	check(ES_WIFI_GetMACAddress(&g_obj, mac, 6) == ES_WIFI_STATUS_OK && mac[0] == 0xC4 && mac[5] == 0x5E, "Z5: the MAC");

	// The scan, both of ST's ways: F0=2 and MR from 3.5.2.5 (the firmware
	// I? gave), one F0 before. (No SSID with a comma here: ST's strtok
	// would split it; the driver's test has one.)
	{
		std::vector<SimIsm43362::Ap> keep = g_sim.aps;
		SimIsm43362::Ap cafe{"cafe", ""};
		cafe.bssid = "A0:11:22:33:44:02"; cafe.rssi = -70; cafe.channel = 6; cafe.security = "Open";
		SimIsm43362::Ap hid{"x", "pw123456"};
		hid.rssi = -30; hid.channel = 11; hid.hidden = true;
		g_sim.aps[0].bssid = "A0:11:22:33:44:01"; g_sim.aps[0].rssi = -50; g_sim.aps[0].channel = 1;
		g_sim.aps.push_back(cafe);
		g_sim.aps.push_back(hid);
		for (int pass = 0; pass < 2; ++pass) {
			if (pass == 1) std::strcpy(reinterpret_cast<char*>(g_obj.FW_Rev), "C3.5.2.3.BETA9");
			ES_WIFI_APs_t aps;
			std::memset(&aps, 0, sizeof aps);
			const int scans = g_sim.scans;
			check(ES_WIFI_ListAccessPoints(&g_obj, &aps) == ES_WIFI_STATUS_OK && g_sim.scans == scans + 1,
			      pass ? "ListAccessPoints, older firmware (F0)" : "ListAccessPoints (F0=2, MR...)");
			check(aps.nbr == 3, "ST counts 3 (the hidden one too)");
			check(std::strcmp(reinterpret_cast<char*>(aps.AP[0].SSID), "home") == 0 && aps.AP[0].RSSI == -50 &&
			      aps.AP[0].Channel == 1 && aps.AP[0].Security == ES_WIFI_SEC_WPA2 && aps.AP[0].MAC[0] == 0xA0 &&
			      aps.AP[0].MAC[5] == 0x01, "the first: SSID, RSSI, channel, security, BSSID as ST parses them");
			check(std::strcmp(reinterpret_cast<char*>(aps.AP[1].SSID), "cafe") == 0 && aps.AP[1].RSSI == -70 &&
			      aps.AP[1].Channel == 6 && aps.AP[1].Security == ES_WIFI_SEC_OPEN, "the second, open");
			check(aps.AP[2].SSID[0] == 0 && aps.AP[2].RSSI == -30 && aps.AP[2].Channel == 11, "the hidden one: no SSID");
			check(g_sim.scanMisuse == 0, "MR for each network, nothing else in between");
		}
		std::strcpy(reinterpret_cast<char*>(g_obj.FW_Rev), "C3.5.2.5.STM");
		g_sim.aps = keep;
	}

	check(ES_WIFI_Connect(&g_obj, "home", "wrong", ES_WIFI_SEC_WPA_WPA2) != ES_WIFI_STATUS_OK, "Connect, wrong passphrase: refused");
	check(ES_WIFI_Connect(&g_obj, "home", "correct horse", ES_WIFI_SEC_WPA_WPA2) == ES_WIFI_STATUS_OK, "Connect");
	check(ES_WIFI_IsConnected(&g_obj) == 1, "CS: connected");
	check(ES_WIFI_GetNetworkSettings(&g_obj) == ES_WIFI_STATUS_OK, "C?");
	const ES_WIFI_Network_t& n = g_obj.NetSettings;
	check(std::strcmp(reinterpret_cast<const char*>(n.SSID), "home") == 0 && n.Security == 4 && n.DHCP_IsEnabled == 1,
	      "C?: SSID, security, DHCP");
	check(n.IP_Addr[0] == 192 && n.IP_Addr[3] == 50 && n.IP_Mask[0] == 255 && n.IP_Mask[3] == 0 &&
	      n.Gateway_Addr[3] == 1 && n.DNS1[3] == 1, "C?: address, mask, gateway, DNS");

	uint8_t ip[4] = {0};
	check(ES_WIFI_DNS_LookUp(&g_obj, "example.com", ip, 4) == ES_WIFI_STATUS_OK && ip[0] == 93 && ip[3] == 34, "D0");
	check(ES_WIFI_DNS_LookUp(&g_obj, "nowhere.invalid", ip, 4) != ES_WIFI_STATUS_OK, "D0, unknown name: refused");

	// A client: P0, P1, P2, P4, P3, P9=2, P6=1; S2/S3; R1/R2/R0.
	ES_WIFI_Conn_t c;
	std::memset(&c, 0, sizeof c);
	c.Number = 1;
	c.Type = ES_WIFI_TCP_CONNECTION;
	c.RemotePort = 7;
	c.LocalPort = 0;
	c.RemoteIP[0] = 10; c.RemoteIP[1] = 0; c.RemoteIP[2] = 0; c.RemoteIP[3] = 7;
	check(ES_WIFI_StartClientConnection(&g_obj, &c) == ES_WIFI_STATUS_OK && g_sim.connected(1), "StartClientConnection on socket 1");
	auto d = pattern(1000, 3);
	uint16_t sent = 0, got = 0;
	check(ES_WIFI_SendData(&g_obj, 1, d.data(), static_cast<uint16_t>(d.size()), &sent, 1000) == ES_WIFI_STATUS_OK && sent == 1000,
	      "SendData 1000 bytes (S3=1000)");
	check(g_sim.servers[0].got == d, "the server got them");
	std::vector<uint8_t> rx(1200);
	check(ES_WIFI_ReceiveData(&g_obj, 1, rx.data(), 1200, &got, 100) == ES_WIFI_STATUS_OK && got == 1000 &&
	      std::memcmp(rx.data(), d.data(), 1000) == 0, "ReceiveData: the echo");
	check(ES_WIFI_ReceiveData(&g_obj, 1, rx.data(), 1200, &got, 100) == ES_WIFI_STATUS_OK && got == 0, "ReceiveData: nothing");
	auto odd = pattern(333, 9);
	check(ES_WIFI_SendData(&g_obj, 1, odd.data(), 333, &sent, 1000) == ES_WIFI_STATUS_OK && sent == 333, "SendData, odd length");
	check(ES_WIFI_ReceiveData(&g_obj, 1, rx.data(), 1200, &got, 100) == ES_WIFI_STATUS_OK && got == 333 &&
	      std::memcmp(rx.data(), odd.data(), 333) == 0, "its echo");
	g_sim.remoteClose(1);
	check(ES_WIFI_ReceiveData(&g_obj, 1, rx.data(), 1200, &got, 100) == ES_WIFI_STATUS_UNEXPECTED_CLOSED_SOCKET,
	      "the peer closed: R0's answer is ST's UNEXPECTED_CLOSED_SOCKET");
	check(ES_WIFI_StopClientConnection(&g_obj, &c) != ES_WIFI_STATUS_OK || g_sim.idleSocket(1), "StopClientConnection");

	// A server, as ST's examples run it: PK, P1, P8, P2, P5=11; MR and P?.
	ES_WIFI_Conn_t sc;
	std::memset(&sc, 0, sizeof sc);
	sc.Number = 2;
	sc.Type = ES_WIFI_TCP_CONNECTION;
	sc.LocalPort = 80;
	sc.Backlog = 1;
	check(ES_WIFI_StartServerSingleConn(&g_obj, &sc) == ES_WIFI_STATUS_OK && g_sim.listening(2), "StartServerSingleConn");
	check(ES_WIFI_WaitServerConnection(&g_obj, 300, &sc) == ES_WIFI_STATUS_TIMEOUT, "WaitServerConnection: nobody yet");
	check(g_sim.remoteConnect(80, IpAddress(192, 168, 1, 77), 50123) == 2, "a client connects");
	check(ES_WIFI_WaitServerConnection(&g_obj, 1000, &sc) == ES_WIFI_STATUS_OK, "WaitServerConnection: P? sees it");
	check(sc.RemoteIP[0] == 192 && sc.RemoteIP[3] == 77 && sc.RemotePort == 50123 && sc.LocalPort == 80,
	      "P?: ST reads the peer's address and port");
	check(g_sim.pendingMessages() == 0, "MR's Accepted message read");
	g_sim.remoteSend(2, pattern(500, 4));
	check(ES_WIFI_ReceiveData(&g_obj, 2, rx.data(), 1200, &got, 100) == ES_WIFI_STATUS_OK && got == 500 &&
	      std::memcmp(rx.data(), pattern(500, 4).data(), 500) == 0, "ReceiveData from it");
	check(ES_WIFI_SendData(&g_obj, 2, d.data(), 600, &sent, 1000) == ES_WIFI_STATUS_OK && g_sim.takeToPeer(2).size() == 600,
	      "SendData to it");
	check(ES_WIFI_CloseServerConnection(&g_obj, 2) == ES_WIFI_STATUS_OK && g_sim.listening(2), "CloseServerConnection (P5=10): listening again");
	check(ES_WIFI_StopServerSingleConn(&g_obj, 2) == ES_WIFI_STATUS_OK && g_sim.idleSocket(2), "StopServerSingleConn (P5=0)");

	check(ES_WIFI_Disconnect(&g_obj) == ES_WIFI_STATUS_OK && !g_sim.linked(), "Disconnect (CD)");
	check(ES_WIFI_IsConnected(&g_obj) == 0, "CS: not connected");

	// ST's access point (ES_WIFI_ActivateAP: AS, A1, A2, AC, AT, A0), a
	// phone given an address (MR's [AP DHCP]), and ST's UDP server on it
	// (P0, P1=1, P8, P2, P5=11), ReceiveDataFrom (R1, R2, R0, P?) and
	// SendDataTo (P0, P2, P4, P3, S2, S3): the commands the driver sends
	// for the same things, in the same simulator.
	// ST's flow goes from the network to the access point without a reset;
	// the board's module then refused every P5 (2026-12-08, modelled by
	// apStaleSockets). This test is about the commands' shape: rule off.
	g_sim.apStaleSockets = false;
	ES_WIFI_APConfig_t ap;
	std::memset(&ap, 0, sizeof ap);
	std::strcpy(reinterpret_cast<char*>(ap.SSID), "L475-setup");
	std::strcpy(reinterpret_cast<char*>(ap.Pass), "k7Qm2pXa9z");
	ap.Security = ES_WIFI_SEC_WPA2;
	ap.Channel = 6;
	ap.MaxConnections = 2;
	check(ES_WIFI_ActivateAP(&g_obj, &ap) == ES_WIFI_STATUS_OK, "ActivateAP");
	check(g_sim.apUp() && g_sim.apSsid() == "L475-setup" && g_sim.apSecurity() == 3 && g_sim.apChannel() == 6 &&
	          g_sim.apPass() == "k7Qm2pXa9z" && g_sim.apSsidSpaced == 1,
	      "the AP as asked (ST's \"AS=0, \" space dropped by the simulator: a guess)");
	check(g_obj.NetSettings.IP_Addr[0] == 192 && g_obj.NetSettings.IP_Addr[2] == 10 && g_obj.NetSettings.IP_Addr[3] == 1,
	      "A0's [JOIN   ] line: ST reads the AP's address");
	g_sim.apClientJoin("a4:83:e7:12:34:56", IpAddress(192, 168, 10, 2));
	check(ES_WIFI_WaitAPStateChange(&g_obj) == ES_WIFI_AP_ASSIGNED && g_obj.APSettings.IP_Addr[3] == 2 &&
	          g_obj.APSettings.MAC_Addr[0] == 0xA4 && g_obj.APSettings.MAC_Addr[5] == 0x56,
	      "WaitAPStateChange: MR's [AP DHCP] line, the phone's MAC and address");

	ES_WIFI_Conn_t uc;
	std::memset(&uc, 0, sizeof uc);
	uc.Number = 3;
	uc.Type = ES_WIFI_UDP_CONNECTION;
	uc.LocalPort = 53;
	uc.Backlog = 1;
	check(ES_WIFI_StartServerSingleConn(&g_obj, &uc) == ES_WIFI_STATUS_OK && g_sim.udpServer(3), "StartServerSingleConn, UDP on 53");
	uint8_t from[4] = {0, 0, 0, 0};
	uint16_t fromPort = 0;
	check(ES_WIFI_ReceiveDataFrom(&g_obj, 3, rx.data(), 1200, &got, 100, from, 4, &fromPort) == ES_WIFI_STATUS_OK && got == 0,
	      "ReceiveDataFrom: nothing");
	check(g_sim.udpSend(53, IpAddress(192, 168, 10, 2), 51000, pattern(40, 7)), "a datagram from the phone");
	check(ES_WIFI_ReceiveDataFrom(&g_obj, 3, rx.data(), 1200, &got, 100, from, 4, &fromPort) == ES_WIFI_STATUS_OK && got == 40 &&
	          std::memcmp(rx.data(), pattern(40, 7).data(), 40) == 0 && fromPort == 51000,
	      "ReceiveDataFrom: the datagram, the sender's port from P?'s field 4");
	// ST's two readers of P? disagree on field 1 and 3 (WaitServerConnection
	// takes 1 as the peer, AT_ParseTransportSettings 3); the simulator puts
	// the peer in 1 and the module's own address in 3, so ST's
	// ReceiveDataFrom reports the AP's address. The driver takes whichever
	// of the two isn't its own.
	check(from[0] == 192 && from[2] == 10 && from[3] == 1, "ReceiveDataFrom's address: field 3 (the module's own here)");
	const uint8_t phone[4] = {192, 168, 10, 2};
	check(ES_WIFI_SendDataTo(&g_obj, 3, d.data(), 60, &sent, 1000, phone, 51000) == ES_WIFI_STATUS_OK && sent == 60 &&
	          g_sim.udpSent.size() == 1 && g_sim.udpSent[0].to == IpAddress(192, 168, 10, 2) && g_sim.udpSent[0].port == 51000 &&
	          g_sim.udpSent[0].data == std::vector<uint8_t>(d.begin(), d.begin() + 60),
	      "SendDataTo: the reply to the phone (P4, P3, S3)");
	check(ES_WIFI_StopServerSingleConn(&g_obj, 3) == ES_WIFI_STATUS_OK && !g_sim.udpServer(3), "StopServerSingleConn (P5=0): UDP stopped");

	for (auto& m : g_sim.misuseWhat) std::printf("    misuse: %s\n", m.c_str());
	check(g_sim.misuse == 0, "no misuse");
	std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
