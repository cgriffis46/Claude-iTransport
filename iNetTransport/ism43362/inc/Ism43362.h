#pragma once
/*
 * Ism43362.h
 *
 *  The Inventek ISM43362 (eS-WiFi) module in SPI mode as a Wi-Fi
 *  interface: the B-L475E-IOT01A's Wi-Fi. A non-blocking state machine
 *  over an iEsWifiBus (iEsWifiBus.h), handed to an xWifi like the other
 *  iWifiDevice drivers:
 *
 *      Stm32EsWifiSpiBus bus(...);          // owned by the application
 *      eswifi::Ism43362 wifi(param, bus);   // holds a reference to it
 *      xWifi net(wifi);
 *
 *  The module does TCP, DHCP and DNS itself; this driver sends it the
 *  AT-style commands ST's es_wifi.c (STM32CubeL4, B-L475E-IOT01A WiFi
 *  examples) and Zephyr's eswifi driver send, one at a time, and polls:
 *   - join: C1 SSID, C2 passphrase, C3 security, C4=1 (DHCP), C0; the
 *     address from C0's "[JOIN   ] SSID,ip,..." line, the rest from C?;
 *   - while joined, CS (still joined?) and CR (RSSI) every linkPollMs;
 *     a lost link drops every socket and the driver joins again by itself
 *     every rejoinMs;
 *   - sockets 0..3 are the module's: P0 selects one; a client is P1 TCP,
 *     P3 address, P4 port, P2 local port, P6=1; a server P1, P2, P8=1
 *     (backlog), P5=1; a peer's connection is seen with P? (field 2 not
 *     0.0.0.0, as ST's WaitServerConnection), and MR (the module's
 *     "[SOMA]...[EOMA]" messages) is read to keep its queue empty;
 *   - receive: R1 (most bytes), R2 (wait), R0, each socket polled every
 *     rxPollMs and again at once after data; an R0 answer with neither OK
 *     nor ERROR is a peer that closed (ST: "unexpected closed socket"),
 *     ERROR a lost connection;
 *   - send: S2 (timeout) once, then "S3=nnnn\r" and the data in one
 *     chip-select window; "-1" in the answer fails the socket;
 *   - close: P6=0 (client) or P5=0 (server);
 *   - scan: as ST's ES_WIFI_ListAccessPoints, by the firmware's version
 *     (I?): before 3.5.2.5 one F0 answers every network, a line each
 *     ("#001,"SSID",MAC,RSSI,rate,type,security,band,channel"); from
 *     3.5.2.5 "F0=2" answers the first and each MR the next, until OK.
 *     Fields are taken from the end, so an SSID with commas is read whole
 *     (ST's strtok isn't); F0's answer cut short at the buffer keeps the
 *     whole lines that came;
 *   - DNS: D0. No time from the module: requestTime() says false (no
 *     SNTP command was found in ST's or Zephyr's code);
 *   - access point (startAccessPoint()): AS=0,SSID, A1 security, A2
 *     passphrase, AC channel, AT clients (ST's ES_WIFI_ActivateAP), then
 *     Zephyr's Z6=address and AD (Param::apStart; ST's A0, whose answer
 *     holds "[JOIN   ] SSID,ip,...", never answered on the board); the
 *     module runs its own DHCP ("[AP DHCP]" messages, counted). ST writes "AS=0, SSID" with a
 *     space: left out here (Zephyr has none), since the module may keep it.
 *     Leaving the access point resets the module: the only stop command
 *     known is Zephyr's AE, unseen here, and a reset is known to work;
 *   - a UDP responder (Param::responder, an iUdpResponder such as a captive
 *     portal's DNS) on the module's socket 3, which the interface then
 *     doesn't get (socketCount() 3): P1=1, P2 port, P5=1 (Zephyr's UDP
 *     server; ST's P5=11 is for TCP's many accepts), while the link is up.
 *     A datagram is R0's answer; P? gives its sender (ST's
 *     ES_WIFI_ReceiveDataFrom); the reply goes with P4 port, P3 address and
 *     S3 (ST's ES_WIFI_SendDataTo, which doubts it: "Are we sure that the
 *     Firmware can change the packet destination without stopping the
 *     socket?"). Whether R0 keeps a datagram whole is not known.
 *  R1, R2 and S2 are sent again only when the value or the socket
 *  changed: whether the module keeps them per socket isn't known here, so
 *  the driver assumes neither.
 *
 *  Not verified on a module: what an R0 answer for a closed connection
 *  looks like beyond "no OK", S3's answer beyond "-1", P?'s fields beyond
 *  ST's parse, C0's answer when the join fails, how long commands take.
 *  Inventek's command reference couldn't be read here; everything is from
 *  ST's and Zephyr's code. Static addresses aren't supported (no command
 *  for them in either): configure() with dhcp false is refused
 *  (DeviceEvent::Failed, nothing started).
 */

#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include "iEsWifiBus.h"
#include "iNetDevice.h"
#include "iUdpResponder.h"

namespace eswifi {

const uint8_t  kSockets = 4;         // Zephyr's ESWIFI_OFFLOAD_MAX_SOCKETS
const uint16_t kRxChunk = 1460;      // most bytes an R0 asks for (Zephyr's)
const uint16_t kTxChunk = 1200;      // most bytes an S3 sends (ST's ES_WIFI_PAYLOAD_SIZE)
const uint16_t kRxBuf   = 1536;      // an answer: R0's data and its framing fit
const uint16_t kTxBuf   = 1216;      // "S3=nnnn\r" + kTxChunk, padded
const uint8_t  kUdpSock = 3;         // the module's socket the UDP responder takes
const uint16_t kUdpBuf  = 512;       // a datagram in, its reply out (a DNS message)

// One answer from the module, for a debug log (Param::answerTap): the command
// as sent up to its '\r' (S3's data left out; C2's passphrase too, and its answer's body), the answer's body (between the
// leading "\r\n" and OK's ending; R0's data is binary), how it was classed,
// and whether it belongs to a scan (F0, F0=2 and its MRs).
struct Answer {
	const char* cmd;
	uint16_t    cmdLen;
	const char* body;
	uint16_t    bodyLen;
	uint8_t     result;              // 0 OK, 1 ERROR, 2 neither
	bool        scan;
	// The module's messages ("[SOMA]...[EOMA]") that came ahead of this
	// answer and were taken off its body (never MR's or a scan's, whose
	// answers are made of them; empty for C2/A2).
	const char* msg = "";
	uint16_t    msgLen = 0;
};

// A command the module didn't finish: the driver resets it.
struct Fault {
	const char* cmd;                 // the command (up to its "\r"; C2's passphrase cut off); "" for the prompt
	uint16_t    cmdLen;
	const char* step;                // "ready" (READY before writing), "write", "answer" (READY to rise), "read"
	bool        timeout;             // else the bus failed or a read was too long
	uint32_t    ms;                  // since the command started (the answer step: since the command went)
	bool        reset = true;        // false: not a fault, an answer slower than Param::slowAnswerMs
	bool        ready = false;       // READY's level then
	uint32_t    rises = 0;           // READY's rises since the command went (0 at "ready"/"write")
};

struct Param {
	uint8_t  security = 4;           // C3 with a passphrase: 4 WPA/WPA2 (ST's ES_WIFI_SEC_WPA_WPA2); 0 without
	uint32_t cmdTimeoutMs = 2000;    // an answer to an ordinary command
	uint32_t slowAnswerMs = 0;       // an answer later than this goes to faultTap with reset false (0: none)
	uint32_t joinTimeoutMs = 20000;  // C0
	uint32_t connectTimeoutMs = 20000;   // P6=1
	uint32_t dnsTimeoutMs = 10000;   // D0
	uint32_t readyTimeoutMs = 2000;  // READY before a command
	uint32_t resetHoldMs = 10;       // RSTN low (ST, Zephyr)
	uint32_t resetWaitMs = 500;      // then this long before the prompt is read (Zephyr)
	uint32_t promptTimeoutMs = 2000; // for the prompt after that
	uint32_t readWaitMs = 30;        // R2: how long R0 waits for data (Zephyr's 30)
	uint32_t sendTimeoutMs = 2000;   // S2
	uint32_t rxPollMs = 50;          // R0 on an idle connection
	uint32_t acceptPollMs = 250;     // MR while a server listens (P? too when peerBackstopMs is 0)
	// P? on a listening socket only after MR (or a message ahead of another
	// answer) says "Accepted" for its port, or once this long after its last
	// P?. On the board every hang in the reset logs outside the access point
	// (16, 2026-12-08..14) was a P? left unanswered, never an MR or an R0,
	// sent as often or more; its module says "[TCP SVR] Accepted <ip>:80".
	// 0: P? every acceptPollMs, as before.
	uint32_t peerBackstopMs = 2000;
	uint32_t msgPollMs = 1000;       // MR (Zephyr polls it every second)
	// MR before every P?, as ST's ES_WIFI_WaitServerConnection ("mandatory
	// to flush MR async messages"): on the board (2026-12-08) a P? with no MR
	// before it froze the module now and then. false: P? alone.
	bool     msgBeforePeer = true;
	uint32_t linkPollMs = 5000;      // CS and CR while joined
	uint32_t rejoinMs = 10000;       // a failed or lost join is tried again; 0 never
	uint32_t restartBackoffMs = 1000;
	uint32_t scanTimeoutMs = 10000;  // F0 / F0=2: the module scans before it answers
	uint8_t  scanMode = 0;           // 0 by the firmware (ST's), 1 one F0, 2 F0=2 and MR
	bool     readyIrq = true;        // the bus wakes the driver (esSetWake); false: poll() asks for 1 ms
	// ST's server (es_wifi.c, its WIFI_StartServer/CloseServerConnection):
	// P5=11 starts it once, P5=10 ends a served connection and the server
	// listens on, so the next listen() on that socket and port sends nothing.
	// false: P5=1 to listen, P5=0 to end a connection (Zephyr's); on the board
	// (C3.5.2.7, 2026-12-08) that took no connection after the third start.
	bool     keepListening = true;
	// A server's set-up: P8=backlog (connections the module queues while one
	// is served, 0..6 in Inventek's flow chart), then, when keepAliveMs isn't
	// 0, PK=1,keepAliveMs (TCP keep-alive). Inventek's multi-connection recipe
	// is 6 and 3000; on the board (C3.5.2.7, 2026-12-16), under four clients'
	// load, its server stopped taking connections with it after "[TCP SVR]
	// Error getting IP address of connected TCP client" until a module reset
	// (P? still saying it ran; CR took 1.5 s meanwhile), while 1 and no PK
	// served 125 a minute for 5 minutes and recovered. The module announced
	// connections ("Accepted") either way.
	uint8_t  backlog = 1;
	uint16_t keepAliveMs = 0;
	// After a P5=10 no command goes to the module for this long. On the board
	// (C3.5.2.7, 2026-12-08) a P? 1 ms after P5=10, with a second browser's
	// connection waiting, was never answered (READY held low): the module
	// seems to take the waiting connection then. 300 is a guess; 0: none.
	uint32_t releaseSettleMs = 300;
	// The access point (startAccessPoint()): A1 with a passphrase (ST's
	// ES_WIFI_SecurityType_t: 3 WPA2) and AT, the most phones at once (the
	// module's limit isn't known here).
	uint8_t  apSecurity = 3;
	uint8_t  apMaxClients = 2;
	// How the access point is started, after AS, A1, A2, AC and AT:
	// - AD: Zephyr's (eswifi_core.c): Z6=apAddress, then AD; its answer only
	//   needs OK. The address is apAddress unless the answer has a
	//   "[JOIN   ]" line. The default: on the board (C3.5.2.7, 2026-12-08)
	//   ST's A0 brought the access point up (a laptop joined) but never
	//   answered, READY low for 20 s, so the module was reset each time.
	// - A0: ST's (ES_WIFI_ActivateAP), the address from its "[JOIN   ]".
	enum class ApStart : uint8_t { AD, A0 };
	ApStart  apStart = ApStart::AD;
	// How long AD or A0 may take to answer before the module is reset. A0
	// seems to answer only once its own setup page (the module's web server)
	// has been submitted (a guess from the board, where it never answered in
	// 20 s; Inventek's manual not read): give it minutes to try that page.
	uint32_t apStartTimeoutMs = 20000;
	IpAddress apAddress{192, 168, 10, 1};   // Z6 (AD only); a guess at a private subnet
	// A UDP responder on socket 3 (the interface gets 0..2), answering on
	// responderPort while the link is up. nullptr: none, four sockets.
	iUdpResponder* responder = nullptr;
	uint16_t responderPort = 53;
	uint32_t responderRetryMs = 1000; // its set-up failed: tried again after this
	// Server starts (P5=1, P5=11) refused "[TCP  RC] Already Connected" this
	// many times in a row reset the module. On the board (C3.5.2.7,
	// 2026-12-14, after C0 "Already connected!", CD, C0) every start was
	// refused so for good, P5=0 between them or not: the web server never
	// came back. 0: never (the old way, P5=0 and retry). Counted per socket
	// (the web server's and the UDP responder's apart), cleared only by that
	// socket's own successful start.
	uint8_t  staleStartResets = 2;
	// And staleWindowCount such refusals on any sockets within staleWindowMs
	// reset it too, whatever started between them. On the board (2026-12-15,
	// four browsers' load, no link lost) P5=1 and P5=11 were refused in turn
	// about every 1.2 s for minutes (errors 103 to 315 in 8 min), the web
	// server still taking connections between, and no reset came: a shared
	// in-a-row count was likely cleared by the starts that worked. 0: off.
	uint8_t  staleWindowCount = 6;
	uint32_t staleWindowMs = 30000;
	// A P? that shows a peer (address and client port) another socket holds,
	// or let go of (P5=10, P6=0) less than this long ago, resets the module
	// (stats().doubleClaims; faultTap step "answer (a peer on two sockets)").
	// On the board (C3.5.2.7, 2026-12-19, servers on 80 and 502) a browser's
	// connection was shown by P? on both sockets: the web server answered and
	// let it go, the Modbus server read the browser's next request from it
	// and let it go again, and the module took no connection after that until
	// it came back by itself minutes later. It seems to give a new connection
	// to whichever server's P? asks first, whatever its port: two TCP servers
	// can't be told apart on that firmware, and this only limits the damage.
	// 0: off (the connection is taken by both).
	uint32_t doubleClaimMs = 10000;
	// A0's own setup page (Inventek's manual DOC-UM-20035-4.3): once a network
	// is picked there the module joins it as a station and A0 answers with
	// its "[JOIN   ]" line (an SSID other than the access point's). The
	// driver then reads C? and calls this from poll() with the network's
	// SSID, passphrase (empty: open) and C?'s security field, so the
	// application can store them; it rejoins that network itself from then
	// on. Must not call the driver; the strings are valid only during the
	// call. nullptr: none.
	void   (*provisioned)(void* ctx, const char* ssid, const char* pass, uint8_t security) = nullptr;
	void*    provisionedCtx = nullptr;
	// Called from poll() with every answer, before the driver acts on it; must
	// not call the driver. nullptr: none.
	void   (*answerTap)(void* ctx, const Answer& a) = nullptr;
	void*    answerCtx = nullptr;
	// Called from poll() when a command fails and the module is reset; must
	// not call the driver. nullptr: none.
	void   (*faultTap)(void* ctx, const Fault& f) = nullptr;
	void*    faultCtx = nullptr;
};

struct Stats {
	uint32_t commands, errors, timeouts, restarts, joins, linkLosses, rxBytes, txBytes;
	uint32_t relistens;   // a listen started again: the module took a connection that was gone before P? saw it
	uint32_t cleanups;    // P5=0 sent ahead of a set-up for a server the module may have kept
	uint32_t apAssigned;  // "[AP DHCP]" messages: the module's DHCP gave a phone an address
	uint32_t udpIn, udpOut, udpDropped;   // responder datagrams read, replies sent, given up
	uint32_t udpStarts;   // its UDP server started
	uint32_t provisioned; // networks joined from A0's setup page, passphrase read (Param::provisioned)
	uint32_t staleResets; // module resets for servers refused "Already Connected" (Param::staleStartResets, staleWindowCount)
	uint32_t alreadyRefused; // server starts refused "Already Connected"
	uint32_t joinsKept;      // join() of the network already joined: nothing sent
	uint32_t joinResets;     // join() of another network: the module reset first
	uint32_t peerPolls;   // P? sent on listening sockets
	uint32_t peerOnAccept;// of them, after an "Accepted" message
	uint32_t acceptsInMr; // "Accepted" messages read in MR's answers
	uint32_t acceptsAhead;// "Accepted" messages found ahead of another command's answer
	uint32_t doubleClaims;// module resets for a peer shown on two sockets (Param::doubleClaimMs)
};

enum class State : uint8_t {
	Unconfigured, ResetHold, ResetWait, Idle, Command, Backoff
};

class Ism43362 : public iWifiDevice {
public:
	// bus: owned by the caller, outlives this.
	Ism43362(const Param& p, iEsWifiBus& bus) : _p(p), _bus(bus) {}

	// iNetDevice
	void attach(iNetDeviceHost& host) override;
	uint8_t socketCount() const override { return _p.responder ? kUdpSock : kSockets; }
	void configure(const NetConfig& cfg) override;
	uint32_t poll(uint32_t nowMs) override;
	bool connect(uint8_t s, const IpAddress& ip, uint16_t port, uint16_t localPort) override;
	bool listen(uint8_t s, uint16_t port) override;
	void close(uint8_t s) override;
	void interrupt() override {}
	bool resolve(const char* name) override;
	bool requestTime(const char*) override { return false; }

	// iWifiDevice
	bool scan(WifiNetwork* out, uint8_t max) override;
	void join(const char* ssid, const char* passphrase) override;
	void leave() override;
	int8_t rssi() const override { return _linkUp && !_apUp ? _rssi : 0; }
	bool startAccessPoint(const char* ssid, const char* passphrase, uint8_t channel) override;
	bool accessPoint() const override { return _linkUp && _apUp; }
	// The UDP responder's server runs on the module.
	bool responderRunning() const { return _udp.st == Udp::Running; }

	State state() const { return _state; }
	bool ready() const { return _ready; }
	bool linkUp() const { return _linkUp; }
	const NetConfig& address() const { return _net; }
	const MacAddress& mac() const { return _mac; }
	// I?'s firmware field (ST's FW_Rev), written before DeviceEvent::Ready.
	const char* firmware() const { return _fw; }
	Stats stats() const;

private:
	// What the command in flight is for: its answer goes to finish().
	enum class Op : uint8_t {
		None, Prompt, Info, Mac, SetSsid, SetPass, SetSec, SetDhcp, Join, Settings, Leave,
		LinkState, Rssi, Messages, Select, Stop, SetType, SetLocalPort, SetRemoteIp,
		SetRemotePort, SetBacklog, Start, Release, Peer, SetReadLen, SetReadWait, Read, SetSendWait,
		Send, Dns, ScanAll, ScanFirst, ScanNext,
		ApStart,                 // A0 or AD
		ApAddress,               // Z6
		UdpSetup, UdpRead, UdpPeer, UdpSetPort, UdpSetIp, UdpSend
	};
	enum class Res : uint8_t { Ok, Error, Other };
	enum class Phase : uint8_t { WaitReady, Writing, WaitAnswer, Reading };

	struct Sock {
		enum Mode : uint8_t { Closed, Listening, Established };
		Mode      mode = Closed;
		bool      server = false;        // P5's (listen) rather than P6's
		bool      req = false;           // connect()/listen()/close() not started yet
		Mode      want = Closed;         // what req asks for
		IpAddress ip;
		uint16_t  port = 0;
		uint16_t  localPort = 0;
		uint16_t  peerPort = 0;          // a server's connection: the client's port, from P?
		bool      peerHeld = false;      // ip/peerPort are a server's connection, held or let go at peerEnd
		uint32_t  peerEnd = 0;           // ms: when it was let go (peerHeld and not Established)
		uint8_t   step = 0;              // in the request's command list
		uint32_t  nextRx = 0;            // ms: R0 due
		uint32_t  nextPeer = 0;          // ms: P? due
		uint16_t  r1 = 0, r2 = 0xFFFF, s2 = 0xFFFF;   // last values set while this socket was selected
		uint32_t  gen = 0;               // bumped by each request: an older one's answers are ignored
		SocketEvent closeEv = SocketEvent::Closed;   // what the close in progress ends with
		bool      acceptSeen = false;    // the module said "Accepted" for this socket's port; P? to show the peer
		bool      acceptWaiting = false; // an "Accepted" for its port came while it served a connection: P? at the next listen
		bool      acceptForPort = false; // that "Accepted" named this socket's port (not a client's): no peer at P? means it went
		bool      kept = false;          // Closed here, but the module's server listens on (P5=10)
		uint16_t  keptPort = 0;          // on this port
		bool      leftoverClient = false; // a client the module may still run (link lost, no reset): P6=0 first
	};

	// The command engine.
	bool command(Op op, uint32_t timeoutMs, uint32_t nowMs);   // sends _tx[0.._txLen)
	bool text(Op op, uint32_t timeoutMs, uint32_t nowMs, const char* t);
	bool sockCmd(uint8_t s, Op op, uint32_t timeoutMs, uint32_t nowMs);
	void put(const char* t);
	void putU(uint32_t v);
	void putIp(const IpAddress& ip);
	uint32_t waitFor(uint32_t nowMs, uint32_t start, uint32_t limit) const;
	uint32_t runCommand(uint32_t nowMs);
	Res classify();
	void finish(Res r, uint32_t nowMs);
	void cleanedUp(uint8_t s);
	void clearLeftovers();
	bool claimedElsewhere(uint8_t s, const IpAddress& ip, uint16_t port, uint32_t nowMs) const;
	// step: what faultTap reports (nullptr: the command's phase).
	uint32_t fault(uint32_t nowMs, bool timeout, const char* step = nullptr);
	// A server start refused: "Already Connected" counted toward a reset
	// (true: the module was reset, the caller returns).
	bool startRefused(uint8_t sock, uint32_t nowMs);

	uint32_t idle(uint32_t nowMs);
	bool nextJoin(uint32_t nowMs);
	void scanLine(const char* line, size_t len);
	void scanLines(bool lastWhole);
	void scanDone(int count);
	bool scanEach() const;
	bool nextSockReq(uint8_t s, uint32_t nowMs);
	bool nextSend(uint8_t s, uint32_t nowMs);
	bool nextRead(uint8_t s, uint32_t nowMs);
	bool nextPeer(uint8_t s, uint32_t nowMs);
	bool select(uint8_t s, uint32_t nowMs);
	bool nextUdpSetup(uint32_t nowMs);
	bool nextUdp(uint32_t nowMs);
	void finishUdp(Op op, Res r, uint32_t nowMs);
	void udpOff(bool stopFirst, uint32_t retryAt);
	void udpNext(uint32_t nowMs) { _udp.phase = 0; _udp.nextRx = nowMs; }
	bool secretCmd() const;
	void pageSettings(int k);

	void startReset(uint32_t nowMs);
	void loseLink(bool lost);
	void dropSockets(SocketEvent ev);
	uint32_t markAccepted(const char* text, size_t n, uint32_t nowMs);
	bool anyListening() const;
	uint32_t peerGap() const { return _p.peerBackstopMs ? _p.peerBackstopMs : _p.acceptPollMs; }
	void joinFailed(uint32_t nowMs);
	void reqFailed(uint8_t s);
	void sockFail(uint8_t s, uint32_t nowMs);
	void sockClosed(uint8_t s);
	bool due(uint32_t nowMs, uint32_t at) const { return (int32_t)(nowMs - at) >= 0; }
	uint32_t until(uint32_t nowMs, uint32_t at) const {
		return due(nowMs, at) ? 0 : at - nowMs;
	}

	void emitDev(DeviceEvent e) { if (_host) _host->deviceEvent(e); }
	void emitSock(uint8_t s, SocketEvent e) { if (_host) _host->socketEvent(s, e); }
	static void wakeThunk(void* ctx);

	static bool parseMac(const char* s, MacAddress& m);
	static void addNetwork(WifiNetwork* out, uint8_t max, uint8_t& count, const WifiNetwork& n);

	Param          _p;
	iEsWifiBus&    _bus;
	iNetDeviceHost* _host = nullptr;

	State    _state = State::Unconfigured;
	uint32_t _since = 0;
	bool     _configured = false;
	bool     _restartReq = false;         // configure(): reset at the next poll
	bool     _joinAsap = false;           // join(): start at the next poll
	bool     _ready = false;
	bool     _linkUp = false;
	uint8_t  _initStep = 0;
	NetConfig _net;
	MacAddress _mac;
	char     _fw[25] = {0};

	// Wi-Fi.
	bool     _wantJoin = false;          // credentials given and not left
	bool     _joinNow = false;           // a join is due
	bool     _joining = false;
	bool     _leaveReq = false;
	uint8_t  _joinStep = 0;
	uint32_t _nextJoin = 0;
	bool     _reportJoinFail = false;    // join(): JoinFailed for this attempt
	char     _ssid[33] = {0};
	char     _pass[65] = {0};
	bool     _apMode = false;            // what's wanted is the access point (startAccessPoint())
	bool     _apUp = false;              // the link up is the access point
	uint8_t  _apChannel = 1;
	int8_t   _rssi = 0;
	uint32_t _nextLink = 0;
	uint8_t  _linkStep = 0;
	uint32_t _nextMsg = 0;
	uint32_t _lastMsg = 0;        // ms: the last MR answered (the accept cadence)
	bool     _msgSeen = false;    // _lastMsg is set
	bool     _msgFresh = false;   // an MR answered, nothing but P0 since: P? may go

	// Scan.
	bool         _scanReq = false;
	bool         _scanBusy = false;
	bool         _scanNext = false;  // an MR for the next network is due
	WifiNetwork* _scanOut = nullptr;
	uint8_t      _scanMax = 0;
	uint8_t      _scanCount = 0;
	uint8_t      _scanSteps = 0;     // F0=2/MR answers taken (a module that never says OK is stopped)

	// DNS.
	bool     _dnsReq = false;
	bool     _dnsBusy = false;
	char     _dnsName[128] = {0};

	// The UDP responder (socket kUdpSock; its R1/R2/S2 cache is _s[kUdpSock]'s).
	struct Udp {
		enum St : uint8_t { Off, Setup, Running } st = Off;
		uint8_t   step = 0;              // in the set-up
		bool      stopFirst = false;     // P5=0 before the set-up (a server may run there)
		uint32_t  retryAt = 0;
		uint32_t  nextRx = 0;
		uint8_t   phase = 0;             // 0 read, 1 sender (P?), 2 P4, 3 P3, 4 S2/S3
		uint16_t  len = 0;               // the datagram, then the reply, in _udpBuf
		IpAddress from;
		uint16_t  fromPort = 0;
	};
	Udp      _udp;
	uint8_t  _udpBuf[kUdpBuf];

	// Sockets.
	Sock     _s[kSockets];
	int8_t   _sel = -1;                  // the socket P0 last selected; -1 unknown
	uint32_t _nowMs = 0;                 // poll()'s nowMs (sockClosed() has none)
	uint16_t _r1 = 0, _r2 = 0xFFFF, _s2 = 0xFFFF;   // last values sent, whatever the socket
	uint8_t  _rr = 0;                    // round robin start
	int8_t   _opSock = -1;               // the socket the command in flight is for
	uint32_t _opGen = 0;                 // that socket's gen when the command went
	uint16_t _pending = 0;               // the R1/R2/S2 value in flight
	uint16_t _sendLen = 0;

	// The command in flight.
	Op       _op = Op::None;
	Phase    _phase = Phase::WaitReady;
	uint32_t _cmdStart = 0;
	uint32_t _cmdTimeout = 0;
	uint32_t _rises = 0;
	bool     _settling = false;   // a P5=10 went: nothing until _settleUntil
	uint32_t _settleUntil = 0;
	uint16_t _txLen = 0;
	uint8_t  _tx[kTxBuf];
	uint8_t  _rx[kRxBuf + 2];
	uint16_t _rxLen = 0;
	char*    _body = nullptr;            // into _rx, NUL-terminated
	uint16_t _bodyLen = 0;
	const char* _msg = nullptr;   // "[SOMA]...[EOMA]" messages the module put ahead of an answer (not MR's or a scan's)
	uint16_t _msgLen = 0;
	// The module has joined or run a socket since its last reset. The
	// access point starts on a module reset first then: on the board
	// (C3.5.2.7, 2026-12-08), after CD from a network whose web server and
	// UDP server were running, every P5=1/P5=11 on the access point answered
	// "[TCP  RC] Already Connected" and P5=0 didn't clear it.
	bool _usedSinceReset = false;
	// A0's page joined a network: C? next gives its passphrase for
	// Param::provisioned.
	bool _fromPage = false;
	// join() of another network on a module that has joined or run sockets:
	// leave by a module reset, not CD (nextStep).
	bool _resetToJoin = false;
	bool _staleJoin = false;      // C0 said "Already connected!": leave (CD) first, then join
	uint8_t _alreadyRefused[kSockets] = {};  // server starts refused "Already Connected" in a row, per socket
	uint8_t _refusedInWindow = 0;            // such refusals since _refusedWindowStart
	uint32_t _refusedWindowStart = 0;
	// The module may still run a server the driver no longer knows of (the
	// link was lost without a reset, or a server start was refused): the next
	// set-up sends P5=0 first. On the board P5=0 stopped every socket's
	// server, so the other servers are failed with it and listen again.
	bool _leftoverServer = false;
	int8_t _cleanupSock = -1;     // the socket whose set-up sent that P5=0
	void stripMessages();

	std::atomic<uint32_t> _stCommands{0}, _stErrors{0}, _stTimeouts{0}, _stRestarts{0},
		_stJoins{0}, _stLinkLosses{0}, _stRx{0}, _stTx{0}, _stRelistens{0}, _stCleanups{0},
		_stApAssigned{0}, _stUdpIn{0}, _stUdpOut{0}, _stUdpDropped{0}, _stUdpStarts{0}, _stProvisioned{0},
		_stStaleResets{0}, _stAlreadyRefused{0}, _stPeerPolls{0}, _stPeerOnAccept{0},
		_stAcceptsInMr{0}, _stAcceptsAhead{0}, _stJoinsKept{0}, _stJoinResets{0}, _stDoubleClaims{0};
};

} // namespace eswifi
