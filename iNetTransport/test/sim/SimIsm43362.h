#pragma once
/*
 * SimIsm43362.h
 *
 * A simulated Inventek ISM43362 (eS-WiFi) in SPI mode, as an iEsWifiBus:
 * the CMD/DATA READY line, chip-select windows of bytes, and the module's
 * AT-style commands behind them, with a network around it (access points,
 * a DNS table, remote TCP servers and clients).
 *
 * What it does is what ST's es_wifi.c and Zephyr's eswifi driver expect of
 * the module (Inventek's command reference couldn't be read here). Guessed,
 * where neither pins it down:
 *  - timing (procMs and the rest), and that READY rises again once an
 *    answer has been read (ST waits for it before each command);
 *  - an R0 on a connection the peer closed, once its data is read:
 *    closedAnswer, made up: no OK, no ERROR, ending "\r\n> " and at least
 *    8 bytes after the leading "\r\n" (what ST's AT_RequestReceiveData
 *    needs to call it "unexpected closed socket"; shorter is its I/O error);
 *  - S3's answer: the count sent; "-1" when not connected;
 *  - P?'s fields: protocol, peer address (0.0.0.0 while nobody is
 *    connected: ST's check), local port, the module's address, peer port,
 *    then made-up flags;
 *  - C0's answer when the join fails: ERROR;
 *  - whether R1, R2 and S2 are kept per socket (perSocketSettings) or once;
 *  - the error text ("\r\nERROR" is what ST looks for);
 *  - P5=11 (ST) is taken as P5=1 (Zephyr), P5=10 (ST) ends the client's
 *    connection and listens again; P9 and PK are only answered OK;
 *  - the access point (ST's ES_WIFI_ActivateAP): AS=0,SSID, A1, A2, AC, AT,
 *    then A0 answers "[JOIN   ] SSID,apIp,0,0"; AE (Zephyr's) stops it;
 *    apIp 192.168.10.1 is made up. A phone given an address is the message
 *    "[AP DHCP] Assigned <MAC> to <ip>" (worded to fit ST's token count);
 *  - a UDP server (P1=1, P5=1): each R0 answers one datagram whole (cut at
 *    R1, the rest lost), P? then shows its sender as a TCP peer is shown, and
 *    S3 sends a datagram to P3:P4 if they were set, else to that sender.
 *
 * Transfers end at the next tick(): one ms of simulated time.
 */

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>
#include "iEsWifiBus.h"
#include "NetTypes.h"

class SimIsm43362 : public iEsWifiBus {
public:
	struct Ap {
		std::string ssid, pass;
		bool online = true;
		// What a scan (F0) reports: the BSSID, RSSI, channel and security
		// text (ST's ParseSecurity reads "Open", "WEP", "WPA", "WPA2", "WPA
		// WPA2", "WPA2 TKIP"; the rest of each, such as " AES", made up).
		std::string bssid = "00:11:22:33:44:55";
		int rssi = -60, channel = 6;
		std::string security = "WPA2 AES";
		bool hidden = false;             // scanned with an empty SSID
	};
	struct Server {                      // a TCP server out on the network
		IpAddress ip;
		uint16_t port;
		bool echo = true;                // sends back what it gets
		std::vector<uint8_t> got;        // everything it was sent
	};

	// --- the world --------------------------------------------------------
	std::vector<Ap> aps;
	std::map<std::string, IpAddress> dnsTable;
	std::vector<Server> servers;
	IpAddress leaseIp{192, 168, 1, 50}, leaseMask{255, 255, 255, 0},
		leaseGw{192, 168, 1, 1}, leaseDns{192, 168, 1, 1};
	int8_t rssiDbm = -47;
	IpAddress apIp{192, 168, 10, 1};

	// --- behaviour -------------------------------------------------------------
	uint32_t bootMs = 300;               // after RSTN rises, READY with the prompt
	uint32_t procMs = 1;                 // an ordinary command
	uint32_t joinMs = 300, joinFailMs = 1500;
	uint32_t connectMs = 20, connectFailMs = 500;
	uint32_t dnsMs = 20;
	bool perSocketSettings = true;       // R1/R2/S2 kept per socket (else once)
	// The firmware I? reports: from C3.5.2.5 ST scans with F0=2 and MR, before
	// it with one F0. Either is answered whatever this says.
	std::string firmware = "C3.5.2.5.STM";
	uint32_t scanMs = 2500;              // F0: the module scans first (made up)
	bool scanError = false;              // F0 / F0=2 answer ERROR
	// C2 answers ERROR and repeats what it was given (made up: whether the
	// module does isn't known), so a log of answers must not see it.
	bool passErrorEcho = false;
	// As the board's module answered F0=2 (2026-12-08): each line as
	// "[SOMA]#001,...[EOMA]"; each MR answer starts with a line feed and
	// "\r\n" before its network, and one more such answer comes before OK.
	bool somaScan = false;
	// As the board's module (C3.5.2.7, 2026-12-08): P5=0 on any socket answers
	// "[TCP TSK] Killed" and stops every socket's server (it stopped another
	// socket's listen there); P6=0 with no client answers OK too.
	bool stopsLikeBoard = false;
	// As the board's module (2026-12-08): messages waiting for MR come at the
	// start of the next answer instead ("[SOMA]...[EOMA]\r\n\r\n0,..." for a
	// P?), and are taken by it; not R0's (its data) or a scan's (made up).
	bool messagesAhead = false;
	// As the board's module seemed to (2026-12-08): a server whose client
	// leaves ends with it; P? then shows no peer, and no client is taken
	// until P5=1 again.
	bool serverOneShot = false;
	// As the board's module seemed to (2026-12-08): a server stopped with
	// P5=0 and started again with P5=1 each connection took nothing after
	// the third start. A server started after this many since the reset
	// answers OK but takes no connection (0: no limit; made up as a count).
	int serverStarts = 0;
	int serverStartsSeen = 0;            // P5=1/P5=11 answered OK since the reset
	int releases = 0;                    // P5=10 answered OK
	int csZero = 0;                      // this many CS answers "0" while still joined (a misread)
	// Made up (what the board's module does isn't known): CD and a lost
	// network leave a server's socket taken, a server that takes nothing.
	// P5=11 on it is refused until P5=0 clears it.
	bool leavesServers = false;
	int settingsExtra = 0;               // C?: this many more fields after ST's twelve (the real count isn't known)
	bool shortEmpty = false;             // an empty answer as "\r\nOK\r\n> " (else "\r\n\r\nOK\r\n> ", as ST's R0 parse implies)
	uint32_t dropLagMs = 1;
	std::string closedAnswer = "\r\nSocket closed\r\n> ";              // READY stays high this long after a command's window

	// --- faults -------------------------------------------------------------------
	bool absent = false;                 // READY never rises
	bool hang = false;                   // takes commands, never answers
	// A0 starts the access point but never answers (the board's module,
	// C3.5.2.7, 2026-12-08: a laptop joined, READY stayed low).
	bool a0Silent = false;
	// AD's answer: OK alone (Zephyr checks only that) or with a [JOIN] line
	// as A0's (made up: what AD answers isn't known).
	bool adJoinLine = false;
	int a0Silences = 0;                  // A0s left unanswered (a0Silent)
	// The board (C3.5.2.7, 2026-12-08): once a socket has been used on a
	// joined network, an access point started after CD without a reset
	// refuses every P5=1/P5=11 with "[TCP  RC] Already Connected" (P5=0
	// doesn't help). Counted in apStaleRefusals.
	bool apStaleSockets = true;
	int apStaleRefusals = 0;
	// The board (C3.5.2.7, 2026-12-14): the same after CD and a rejoin as a
	// station: every P5=1 and P5=11 refused "[TCP  RC] Already Connected", P5=0
	// between them or not, until a reset. Off by default (older tests model
	// the guess that P5=0 clears it). Counted in staleRefusals.
	bool rejoinStaleSockets = false;
	int staleRefusals = 0;
	// The same refusals with the link up and no rejoin (the board, 2026-12-15,
	// under four web clients: made up as to why). Set by the test.
	bool staleNow = false;
	int staleSocket = -1;   // staleNow on this socket only (-1: every socket)
	// staleNow refuses each socket's starts in turn: refused, taken, refused...
	// (made up: the board's log shows only the errors, 2026-12-15).
	bool staleAlternate = false;
	// The next ignoreSelects P0s are answered OK but not taken (made up: a
	// way for the module's selected socket to differ from the driver's).
	int ignoreSelects = 0;
	int busyRefusals = 0;
	// A start (P5=1/11, P6=1) on a socket in use answers "[TCP  RC] Already
	// Connected", as C6.2.1.11's code does (Ghidra, 2026-12-15); off: the
	// simulator's own "socket busy" ERROR.
	bool busyAlreadyConnected = false;
	bool _staleSkip[4] = {false, false, false, false};
	std::string hangOn;                  // hang from the first command starting with this
	// As the board's module (C3.5.2.7, 2026-12-08) with a second browser's
	// connection waiting: a command taken within this many ms of P5=10's
	// answer hangs the module (READY low for ever). The window is made up;
	// the board's P? came 1 ms after. 0: no such fault.
	uint32_t releaseFreezeMs = 0;
	int releaseFreezes = 0;              // hung that way
	// A guess at the board's later freezes (2026-12-08: a P? about 1 s after
	// P5=10, no MR just before it): a P? while an async message ("Accepted")
	// waits unread hangs the module. ST reads MR before every P? ("mandatory
	// to flush MR async messages", es_wifi.c). Made up; false: no such fault.
	bool peerFreezeWithMsg = false;
	int peerFreezes = 0;                 // hung that way
	// The board's later hangs (2026-12-08..14): now and then a P? is never
	// answered, with or without a socket switch or a message before it. Every
	// peerFreezeEvery-th P? hangs (the board's rate isn't known: roughly one
	// in 10^4..10^5). 0: none. Counted in peerFreezes.
	int peerFreezeEvery = 0;
	int peerCount = 0;                   // P? taken
	bool acceptMessages = true;          // "[TCP SVR] Accepted" for each connection (the board's)
	bool acceptPeerPort = false;         // its port is the client's, not the server's
	bool stuffForever = false;           // READY stays high through a read

	// --- what was seen ---------------------------------------------------------------
	std::vector<std::string> cmds;       // every command, without its "\r" (S3's data left out)
	int misuse = 0;
	std::vector<std::string> misuseWhat;
	int resets = 0;
	int mrRead = 0;                      // MR answers carrying a message
	int scans = 0;                       // F0 and F0=2 taken
	int scanMisuse = 0;                  // anything but MR during an F0=2 scan
	struct UdpOut { IpAddress to; uint16_t port; std::vector<uint8_t> data; };
	std::vector<UdpOut> udpSent;         // datagrams the module sent
	int udpLost = 0;                     // datagrams that came to no UDP server
	int apSsidSpaced = 0;                // AS with spaces after "0," (ST's way)
	std::vector<std::string> errors;     // why each ERROR was answered

	SimIsm43362() { for (auto& s : _s) s = MSock(); }

	// ---------------- iEsWifiBus -------------------------------------------------
	bool esReady() const override { return _ready; }
	uint32_t esReadyRises() const override { return _rises; }
	void esReset(bool asserted) override {
		if (asserted) {
			if (!_inReset) ++resets;
			_inReset = true;
			powerOff();
		} else if (_inReset) {
			_inReset = false;
			_bootAt = _now + bootMs;
			_booting = true;
		}
	}
	bool esBeginWrite(const uint8_t* d, uint16_t len) override {
		if (_xfer != Xfer::None) { bad("write during a transfer"); return false; }
		if (!_ready) bad("write while READY low");
		if (len & 1) bad("odd write length");
		_wbuf.assign(d, d + len);
		_xfer = Xfer::Write;
		_failed = false;
		return true;
	}
	bool esBeginRead(uint8_t* buf, uint16_t max) override {
		if (_xfer != Xfer::None) { bad("read during a transfer"); return false; }
		if (!_ready) bad("read while READY low");
		if (_dropDue || _pendingDue) bad("read before the answer");
		_rbuf = buf;
		_rmax = max;
		_xfer = Xfer::Read;
		_failed = false;
		_truncated = false;
		_rlen = 0;
		return true;
	}
	bool esBusy() const override { return _xfer != Xfer::None; }
	bool esFailed() const override { return _failed; }
	uint16_t esReadLength() const override { return _rlen; }
	bool esReadTruncated() const override { return _truncated; }
	void esSetWake(void (*fn)(void*), void* ctx) override { _wake = fn; _wakeCtx = ctx; }

	// ---------------- the clock ----------------------------------------------------
	void tick(uint32_t nowMs) {
		_now = nowMs;
		if (_booting && due(_bootAt)) {
			_booting = false;
			if (!absent) {
				_answer.assign({0x15, 0x15, '\r', '\n', '>', ' '});
				rise();
			}
		}
		if (_dropDue && due(_dropAt)) {
			_dropDue = false;
			_ready = false;
		}
		if (_xfer == Xfer::Write) {
			_xfer = Xfer::None;
			if (dropLagMs) { _dropDue = true; _dropAt = _now + dropLagMs; }
			else _ready = false;
			if (!_inReset) take();
			wake();
		} else if (_xfer == Xfer::Read) {
			_xfer = Xfer::None;
			if (stuffForever) {
				_failed = true;
			} else {
				size_t n = _answer.size();
				if (n & 1) { _answer.push_back(0x15); ++n; }
				if (n > _rmax) { _truncated = true; n = _rmax; }
				memcpy(_rbuf, _answer.data(), n);
				_rlen = static_cast<uint16_t>(n);
			}
			_answer.clear();
			_ready = false;
			_cmdReadyAt = _now;      // ready for the next command a tick on
			_cmdReadyDue = true;
			wake();
		} else if (_cmdReadyDue && _now != _cmdReadyAt) {
			_cmdReadyDue = false;
			rise();
		}
		if (_pendingDue && !_inReset && !_dropDue) {
			const bool early = _pendingRead && hasData(_pendingSock);
			if (due(_pendingAt) || early) {
				_pendingDue = false;
				if (_pendingRead) _answer = readAnswer(_pendingSock);
				rise();
			}
		}
	}

	// ---------------- the network side ------------------------------------------------
	// A client out there connects to port on the module: the socket that
	// took it, or -1 (nobody listening).
	int remoteConnect(uint16_t port, const IpAddress& from, uint16_t fromPort) {
		if (!_linked) return -1;
		for (int i = 0; i < 4; ++i) {
			MSock& s = _s[i];
			if (s.st == MSock::Server && s.lport == port && !s.dead) {
				s.st = MSock::ServerConn;
				s.peer = from;
				s.peerPort = fromPort;
				s.peerClosed = false;
				s.rx.clear();
				s.toPeer.clear();
				char b[16], m[64];
				// The board's said ":80" for browsers on 2026-12-08 (the listening
				// port), the browser's own port on 2026-12-16 (with P8=6, PK=1).
				std::snprintf(m, sizeof m, "[TCP SVR] Accepted %s:%u", from.format(b),
				              acceptPeerPort ? static_cast<unsigned>(fromPort) : static_cast<unsigned>(port));
				if (acceptMessages) _msgs.push_back(m);
				// The board (C3.5.2.7, 2026-12-19, servers on 80 and 502): P? on
				// the other server's socket showed the same connection. Modelled
				// as that socket holding it too (made up: what the module does
				// inside isn't known).
				if (mirrorTo >= 0 && mirrorTo < 4 && mirrorTo != i && _s[mirrorTo].st == MSock::Server) {
					MSock& o = _s[mirrorTo];
					o.st = MSock::ServerConn;
					o.peer = from;
					o.peerPort = fromPort;
					o.peerClosed = false;
					o.rx.clear();
					o.toPeer.clear();
				}
				return i;
			}
		}
		return -1;
	}
	int mirrorTo = -1;   // a socket whose server also shows each new connection (see remoteConnect)
	// Socket s's server shows this peer now (as mirrorTo, later).
	bool showPeer(int s, const IpAddress& from, uint16_t fromPort) {
		if (s < 0 || s >= 4 || _s[s].st != MSock::Server) return false;
		MSock& o = _s[s];
		o.st = MSock::ServerConn;
		o.peer = from;
		o.peerPort = fromPort;
		o.peerClosed = false;
		o.rx.clear();
		o.toPeer.clear();
		return true;
	}
	// The peer of the module's socket s sends.
	void remoteSend(int s, const std::vector<uint8_t>& d) {
		if (connected(s) && !_s[s].peerClosed) _s[s].rx.insert(_s[s].rx.end(), d.begin(), d.end());
	}
	void remoteClose(int s) {
		if (!connected(s)) return;
		if (serverOneShot && _s[s].st == MSock::ServerConn) {   // the server ends with its connection
			_s[s].st = MSock::Idle;
			_s[s].rx.clear();
			_s[s].peerClosed = false;
			return;
		}
		_s[s].peerClosed = true;
	}
	// What the module's socket s sent its peer (taken).
	std::vector<uint8_t> takeToPeer(int s) {
		std::vector<uint8_t> v;
		v.swap(_s[s].toPeer);
		return v;
	}
	// The access point goes (or the module loses it): not joined, every
	// connection gone.
	void dropLink() { _linked = false; dropSocketsKeepServers(); }
	// A datagram for the module's UDP server on port: false if none listens.
	bool udpSend(uint16_t port, const IpAddress& from, uint16_t fromPort, const std::vector<uint8_t>& d) {
		if (!_linked) { ++udpLost; return false; }
		for (auto& s : _s)
			if (s.st == MSock::UdpServer && s.lport == port) {
				s.dgrams.push_back({from, fromPort, d});
				return true;
			}
		++udpLost;
		return false;
	}
	// A phone joins the access point and the module's DHCP gives it ip.
	void apClientJoin(const std::string& mac, const IpAddress& ip) {
		char b[16];
		_msgs.push_back("[AP DHCP] Assigned " + mac + " to " + ip.format(b));
	}
	// A network picked on A0's page that can't be joined (a wrong
	// passphrase): A0 answers ERROR with an "[AP     ]" line (the board's,
	// C3.5.2.7, 2026-12-09; the rest of the line not seen). A0 has ended, so
	// its access point too (the board took the next A0 and started its page
	// again: "[WEB SVR] Server started"; whether the access point stayed up
	// between them isn't known).
	bool pageJoinFails() {
		if (!_silent) return false;
		_silent = false;
		_ap = false;
		_linked = false;
		errors.push_back("A0 page join");
		answerIn(joinMs, "[AP     ] SSID: " + _apSsid + "  MAC: C4:7F:51:90:E6:C2  ,6,192.168.10.1", false);
		return true;
	}
	// A phone picks a network on A0's own setup page (a0Silent): the module
	// joins it as a station, shuts the access point and answers A0 with C0's
	// form (the board's, C3.5.2.7) or, with manualForm, Inventek's manual's
	// "[JOIN ] SSID" and "[DHCP ] ip" lines.
	// prefix: text ahead of the [JOIN] line (on the board, 2026-12-08: a
	// phone's "[SOMA][AP DHCP] Assigned ...[EOMA]\r\n").
	bool pageJoin(const std::string& ssid, const std::string& pass, bool manualForm = false,
	              const std::string& prefix = std::string()) {
		if (!_silent) return false;
		_silent = false;
		_ap = false;
		_ssid = ssid;
		_pass = pass;
		_sec = pass.empty() ? 0 : 4;
		_dhcp = 1;
		_linked = true;
		char b[16], line[160];
		if (manualForm) std::snprintf(line, sizeof line, "[JOIN ] %s\r\n[DHCP ] %s", ssid.c_str(), leaseIp.format(b));
		else std::snprintf(line, sizeof line, "[JOIN   ] %s,%s,0,0", ssid.c_str(), leaseIp.format(b));
		answerIn(joinMs, prefix + line);
		return true;
	}
	bool apUp() const { return _ap; }
	std::string apSsid() const { return _apSsid; }
	std::string apPass() const { return _apPass; }
	int apSecurity() const { return _apSec; }
	int apChannel() const { return _apCh; }
	bool udpServer(int s) const { return s >= 0 && s < 4 && _s[s].st == MSock::UdpServer; }
	// A server the driver doesn't know of on socket s (one it lost track of):
	// it takes nothing, and P5=11 on s is refused until P5=0.
	void plantServer(int s, uint16_t port) { _s[s] = MSock(); _s[s].st = MSock::Server; _s[s].lport = port; _s[s].dead = true; }

	bool linked() const { return _linked; }
	bool connected(int s) const { return s >= 0 && s < 4 && (_s[s].st == MSock::Client || _s[s].st == MSock::ServerConn); }
	int socketBacklog(int s) const { return _s[s].backlog; }
	int socketKeepAlive(int s) const { return _s[s].keepAliveMs; }
	bool listening(int s) const { return s >= 0 && s < 4 && _s[s].st == MSock::Server; }
	bool idleSocket(int s) const { return _s[s].st == MSock::Idle; }
	size_t pendingMessages() const { return _msgs.size(); }
	void pushMessage(const std::string& m) { _msgs.push_back(m); }
	std::string ssidSet() const { return _ssid; }
	int securitySet() const { return _sec; }
	int count(const std::string& prefix) const {
		int n = 0;
		for (auto& c : cmds) if (c.compare(0, prefix.size(), prefix) == 0) ++n;
		return n;
	}

private:
	enum class Xfer : uint8_t { None, Write, Read };
	struct MSock {
		enum St : uint8_t { Idle, Client, Server, ServerConn, UdpServer } st = Idle;
		struct Dgram { IpAddress from; uint16_t port; std::vector<uint8_t> data; };
		std::deque<Dgram> dgrams;
		int type = 0;
		uint16_t lport = 0, rport = 0;
		int backlog = 0, keepAliveMs = 0;   // the last P8 and PK on this socket
		IpAddress rip;
		IpAddress peer;
		uint16_t peerPort = 0;
		bool peerClosed = false;
		bool dead = false;               // started past serverStarts: takes nothing
		int server = -1;                 // a Client's index in servers
		std::deque<uint8_t> rx;
		std::vector<uint8_t> toPeer;
		uint32_t r1 = 0, r2 = 0, s2 = 0;
	};

	bool due(uint32_t at) const { return static_cast<int32_t>(_now - at) >= 0; }
	void wake() { if (_wake) _wake(_wakeCtx); }
	void rise() {
		if (_inReset) return;
		_ready = true;
		++_rises;
		wake();
	}
	void bad(const char* what) { ++misuse; misuseWhat.push_back(what); }

	void powerOff() {
		_ready = false;
		_booting = false;
		_pendingDue = false;
		_cmdReadyDue = false;
		_dropDue = false;
		_answer.clear();
		_xfer = Xfer::None;
		_linked = false;
		_sel = 0;
		_ssid.clear(); _pass.clear(); _sec = 0; _dhcp = 1; _scanning = false;
		_ap = false; _apSsid.clear(); _apPass.clear(); _apSec = 0; _apCh = 0;
		_silent = false;
		_sockUsed = false; _staleForAp = false;
		_g = MSock();
		_msgs.clear();
		clearSockets();
		serverStartsSeen = 0;
	}
	void clearSockets() { for (auto& s : _s) s = MSock(); }
	void dropSocketsKeepServers() {
		for (auto& s : _s) {
			if (leavesServers && (s.st == MSock::Server || s.st == MSock::ServerConn)) {
				const uint16_t lport = s.lport;
				s = MSock();
				s.st = MSock::Server;
				s.lport = lport;
				s.dead = true;
			} else {
				s = MSock();
			}
		}
	}

	// The answer, later.
	void answerIn(uint32_t ms, const std::string& bodyIn, bool ok = true) {
		_answer.clear();
		std::string body = bodyIn;
		if (messagesAhead && _aheadOk && !_msgs.empty()) {
			std::string m;
			for (auto& x : _msgs) m += "[SOMA]" + x + "[EOMA]";
			_msgs.clear();
			body = m + "\r\n\r\n" + body;
		}
		std::string a = (ok && body.empty() && shortEmpty) ? std::string("\r\nOK\r\n> ")
			: "\r\n" + body + (ok ? "\r\nOK\r\n> " : "\r\nERROR\r\n> ");
		_answer.assign(a.begin(), a.end());
		later(ms);
	}
	void later(uint32_t ms) {
		if (hang || _silent) return;
		_pendingDue = true;
		_pendingRead = false;
		_pendingAt = _now + (ms ? ms : 1);
	}
	void error(const std::string& why) { errors.push_back(why); answerIn(procMs, "", false); }
	void answerRaw(uint32_t ms, const std::string& a) {
		_answer.assign(a.begin(), a.end());
		later(ms);
	}
public:
	// F0's line for one network (ST's AT_ParseAP fields): index, quoted
	// SSID, BSSID, RSSI, max rate, network type, security, band, channel.
	static std::string scanLine(int i, const Ap& ap) {
		char b[200];
		std::snprintf(b, sizeof b, "#%03d,\"%s\",%s,%d,72.20,Infrastructure,%s,2.4GHz,%d", i,
		              ap.hidden ? "" : ap.ssid.c_str(), ap.bssid.c_str(), ap.rssi, ap.security.c_str(), ap.channel);
		return b;
	}
	std::string framed(const std::string& l) {
		if (!somaScan) return l;
		_scanGap = true;
		return "[SOMA]" + l + "[EOMA]";
	}
	std::vector<std::string> scanLines() const {
		std::vector<std::string> v;
		int i = 0;
		for (const auto& ap : aps)
			if (ap.online) v.push_back(scanLine(++i, ap));
		return v;
	}
private:

	bool hasData(int s) const {
		if (_s[s].st == MSock::UdpServer) return !_s[s].dgrams.empty();
		return !_s[s].rx.empty() || (_s[s].peerClosed && connected(s));
	}
	MSock& cfg(int s) { return perSocketSettings ? _s[s] : _g; }

	std::vector<uint8_t> readAnswer(int si) {
		MSock& s = _s[si];
		std::vector<uint8_t> a = {'\r', '\n'};
		if (s.st == MSock::UdpServer) {   // one datagram, cut at R1
			if (s.dgrams.empty() && shortEmpty) a.clear();
			if (!s.dgrams.empty()) {
				MSock::Dgram d = s.dgrams.front();
				s.dgrams.pop_front();
				s.peer = d.from;
				s.peerPort = d.port;
				const size_t n = std::min<size_t>(d.data.size(), cfg(si).r1);
				a.insert(a.end(), d.data.begin(), d.data.begin() + static_cast<long>(n));
			}
			const char* ok = "\r\nOK\r\n> ";
			a.insert(a.end(), ok, ok + 8);
			return a;
		}
		if (s.rx.empty() && s.peerClosed && connected(si)) {
			return std::vector<uint8_t>(closedAnswer.begin(), closedAnswer.end());   // till P6=0 / P5=0 / P5=10
		}
		if (!connected(si)) {
			std::string e = "\r\nERROR\r\n> ";   // nothing there
			a.insert(a.end(), e.begin(), e.end());
			return a;
		}
		const size_t n = std::min<size_t>(s.rx.size(), cfg(si).r1);
		if (n == 0 && shortEmpty) a.clear();
		for (size_t i = 0; i < n; ++i) { a.push_back(s.rx.front()); s.rx.pop_front(); }
		const char* ok = "\r\nOK\r\n> ";
		a.insert(a.end(), ok, ok + 8);
		return a;
	}

	static bool num(const std::string& v, uint32_t& out) {
		if (v.empty()) return false;
		out = 0;
		for (char c : v) { if (c < '0' || c > '9') return false; out = out * 10 + static_cast<uint32_t>(c - '0'); }
		return true;
	}

	// A command arrived (the write window just ended).
	void take() {
		std::vector<uint8_t>& w = _wbuf;
		size_t cr = 0;
		while (cr < w.size() && w[cr] != '\r') ++cr;
		if (cr == w.size()) { bad("command without \\r"); error("x"); return; }
		std::string c(w.begin(), w.begin() + static_cast<long>(cr));
		cmds.push_back(c);
		if (!hangOn.empty() && c.compare(0, hangOn.size(), hangOn) == 0) hang = true;
		if (releaseFreezeMs && _released && static_cast<int32_t>(_now - (_releasedAt + releaseFreezeMs)) < 0) {
			hang = true;
			++releaseFreezes;
		}
		_released = false;
		if (peerFreezeWithMsg && c == "P?" && !_msgs.empty()) {
			hang = true;
			++peerFreezes;
		}
		if (c == "P?" && ++peerCount && peerFreezeEvery && peerCount % peerFreezeEvery == 0) {
			hang = true;
			++peerFreezes;
		}
		// after "\r": S3's data, else padding ("\n", ST's 0x0A)
		std::vector<uint8_t> rest(w.begin() + static_cast<long>(cr) + 1, w.end());
		if (c.compare(0, 3, "S3=") != 0) {
			for (uint8_t b : rest) if (b != 0x0A) { bad("junk after a command"); break; }
		}
		const size_t eq = c.find('=');
		const std::string k = c.substr(0, eq == std::string::npos ? c.size() : eq);
		_aheadOk = k != "MR" && k != "F0";
		const std::string v = eq == std::string::npos ? std::string() : c.substr(eq + 1);
		uint32_t n = 0;
		MSock& s = _s[_sel];
		char b[16], line[160];

		if (_scanning && k != "MR") { ++scanMisuse; _scanning = false; }
		if (k == "I?") {
			answerIn(procMs, "ISM43362-M3G-L44-SPI," + firmware + ",v3.5.2,v1.4.0.rc1,v8.2.1,120000000,Inventek eS-WiFi");
		} else if (k == "F0") {
			++scans;
			if (scanError) return answerIn(scanMs, "", false);
			_scanList = scanLines();
			if (v.empty()) {                 // one answer: every line
				std::string body;
				for (size_t j = 0; j < _scanList.size(); ++j) body += (j ? "\r\n" : "") + framed(_scanList[j]);
				answerIn(scanMs, body);
				return;
			}
			if (v != "2") return error("F0=?");
			// F0=2: the first network now, each MR the next, then OK (no OK
			// before: ST stops at the first answer that has one).
			_scanPos = 0;
			_scanning = true;
			if (_scanList.empty()) { _scanning = false; answerRaw(scanMs, "\r\nOK\r\n> "); return; }
			_scanGap = false;
			answerRaw(scanMs, "\r\n" + framed(_scanList[_scanPos++]) + "\r\n> ");
		} else if (k == "MR" && _scanning) {
			// The board's module: a line feed and "\r\n" before each network
			// after the first, in the same answer; one answer of just that
			// after the last; then OK.
			const std::string lead = somaScan ? "\r\n\n\r\n" : "\r\n";
			if (_scanPos >= _scanList.size()) {
				if (somaScan && _scanGap) { _scanGap = false; answerRaw(procMs, lead + "> "); return; }
				_scanning = false;
				answerRaw(procMs, "\r\nOK\r\n> ");
				return;
			}
			answerRaw(procMs, lead + framed(_scanList[_scanPos++]) + "\r\n> ");
		} else if (k == "AS") {           // "0,SSID" (0: no MAC appended, Zephyr's comment)
			if (v.size() < 3 || v.compare(0, 2, "0,") != 0) return error("AS");
			// ST sends "AS=0, SSID", Zephyr "AS=0,SSID". Whether the module
			// keeps that space isn't known: dropped here (a guess), counted.
			size_t at = 2;
			while (at < v.size() && v[at] == ' ') ++at;
			if (at != 2) ++apSsidSpaced;
			if (at == v.size()) return error("AS");
			_apSsid = v.substr(at);
			answerIn(procMs, "");
		} else if (k == "A1") { if (!num(v, n) || n > 4) return error("sec"); _apSec = static_cast<int>(n); answerIn(procMs, "");
		} else if (k == "A2") { _apPass = v; answerIn(procMs, "");
		} else if (k == "AC") { if (!num(v, n) || n < 1 || n > 13) return error("ch"); _apCh = static_cast<int>(n); answerIn(procMs, "");
		} else if (k == "AT") { if (!num(v, n) || n < 1) return error("max"); answerIn(procMs, "");
		} else if (k == "Z6") {           // the access point's address (Zephyr's)
			IpAddress ip;
			if (!IpAddress::parse(v.c_str(), ip)) return error("ip");
			apIp = ip;
			answerIn(procMs, "");
		} else if (k == "A0" || k == "AD") {
			if (_linked || _apSsid.empty() || (_apSec != 0 && (_apPass.size() < 8 || _apPass.size() > 63)))
				return answerIn(procMs, "", false);
			_ap = true;
			_linked = true;
			if (k == "A0" && a0Silent) { _silent = true; ++a0Silences; return; }
			std::snprintf(line, sizeof line, "[JOIN   ] %s,%s,0,0", _apSsid.c_str(), apIp.format(b));
			answerIn(joinMs, (k == "A0" || adJoinLine) ? std::string(line) : std::string());
		} else if (k == "AE") {
			_ap = false; _linked = false; dropSocketsKeepServers(); answerIn(procMs, "");
		} else if (k == "Z5") {
			answerIn(procMs, "C4:7F:51:0A:B3:5E");
		} else if (k == "C1") {
			// The board's module (2026-12-08): "ERROR: Insufficient Arguments" and a usage line.
			if (v.empty()) return answerIn(procMs, "ERROR: Insufficient Arguments\r\nUsage: C1 <0 - 31 Alphanumeric>", false);
			_ssid = v; answerIn(procMs, "");
		} else if (k == "C2") {
			if (passErrorEcho) return answerIn(procMs, "ERROR: bad passphrase " + v, false);
			_pass = v; answerIn(procMs, "");
		} else if (k == "C3") { if (!num(v, n) || n > 4) return error("sec"); _sec = static_cast<int>(n); answerIn(procMs, "");
		} else if (k == "C4") { if (!num(v, n) || n > 2) return error("dhcp"); _dhcp = static_cast<int>(n); answerIn(procMs, "");
		} else if (k == "C0" && stopsLikeBoard && _linked) {   // the board's answer
			answerIn(procMs, "Already connected!\r\nERROR: Unknown Error\r\nUsage: C0 ", false);
		} else if (k == "C0") {
			bool ok = false;
			for (auto& ap : aps)
				if (ap.online && ap.ssid == _ssid && ap.pass == (_sec ? _pass : std::string()) &&
				    (_sec != 0) == !ap.pass.empty() && _dhcp == 1)
					ok = true;
			if (!ok) { answerIn(joinFailMs, "", false); return; }
			_linked = true;
			std::snprintf(line, sizeof line, "[JOIN   ] %s,%s,0,0", _ssid.c_str(), leaseIp.format(b));
			answerIn(joinMs, line);
		} else if (k == "C?") {
			char m[16], g[16], d[16];
			std::snprintf(line, sizeof line, "%s,%s,%d,%d,0,%s,%s,%s,%s,0.0.0.0,3,0", _ssid.c_str(),
			              _pass.c_str(), _sec, _dhcp, _linked ? leaseIp.format(b) : "0.0.0.0",
			              leaseMask.format(m), leaseGw.format(g), leaseDns.format(d));
			std::string a = line;
			for (int x = 0; x < settingsExtra; ++x) a += ",1";   // fields after ST's twelve
			for (int x = 0; x > settingsExtra && a.rfind(',') != std::string::npos; --x) a.erase(a.rfind(','));   // or fewer
			answerIn(procMs, a);
		} else if (k == "CS") {
			if (csZero > 0) { --csZero; answerIn(procMs, "0"); return; }   // says not joined, though it is
			answerIn(procMs, _linked ? "1" : "0");
		} else if (k == "CR") { std::snprintf(line, sizeof line, "%d", rssiDbm); answerIn(procMs, line);
		} else if (k == "CD") { _linked = false; if (_sockUsed) _staleForAp = true; dropSocketsKeepServers(); answerIn(procMs, "");
		} else if (k == "D0") {
			if (!_linked) return error("not joined");
			auto it = dnsTable.find(v);
			if (it == dnsTable.end()) { answerIn(dnsMs, "", false); return; }
			answerIn(dnsMs, it->second.format(b));
		} else if (k == "MR") {
			std::string m;
			if (_msgs.empty()) m = "[SOMA][EOMA]";
			else { for (auto& x : _msgs) m += "[SOMA]" + x + "[EOMA]"; _msgs.clear(); ++mrRead; }
			answerIn(procMs, m);
		} else if (k == "P0") {
			if (!num(v, n) || n > 3) return error("socket");
			if (ignoreSelects > 0) { --ignoreSelects; answerIn(procMs, ""); return; }
			_sel = static_cast<int>(n);
			answerIn(procMs, "");
		} else if (k == "P1") { if (!num(v, n) || n > 1) return error("type"); s.type = static_cast<int>(n); answerIn(procMs, "");
		} else if (k == "P2") {
			if (!num(v, n) || n > 65535) return error("port");
			// A running server stays on the port it was bound to (an inference
			// from C6.2.1.11's code: P2 sets a field, the bind is at the start).
			if (s.st != MSock::Server && s.st != MSock::ServerConn && s.st != MSock::UdpServer) s.lport = static_cast<uint16_t>(n);
			answerIn(procMs, "");
		} else if (k == "P3") { if (!IpAddress::parse(v.c_str(), s.rip)) return error("ip"); answerIn(procMs, "");
		} else if (k == "P4") { if (!num(v, n) || n == 0 || n > 65535) return error("port"); s.rport = static_cast<uint16_t>(n); answerIn(procMs, "");
		} else if (k == "P8") {   // 0..6, Inventek's flow chart
			if (!num(v, n) || n > 6) return error("backlog");
			s.backlog = static_cast<int>(n);
			answerIn(procMs, "");
		} else if (k == "PK") {   // keep-alive: "0" or "1,<ms>" (Inventek's PK=1,3000); recorded, not modelled
			uint32_t ms = 0;
			if (v == "0") s.keepAliveMs = 0;
			else if (v.compare(0, 2, "1,") == 0 && num(v.substr(2), ms) && ms > 0 && ms <= 65535) s.keepAliveMs = static_cast<int>(ms);
			else return error("keep-alive");
			answerIn(procMs, "");
		} else if (k == "P9") { answerIn(procMs, "");   // ST sends P9=2; meaning not modelled
		} else if (k == "P5") {
			if (!_ap) _sockUsed = true;
			const bool staleHere = staleNow && (staleSocket < 0 || staleSocket == _sel) && v != "0" && v != "10" &&
				!(staleAlternate && (_staleSkip[_sel] = !_staleSkip[_sel]) == false);
			if (!_ap && ((_staleForAp && rejoinStaleSockets) || staleHere) && _linked && v != "0" && v != "10") {
				++staleRefusals;
				return answerIn(procMs, "[TCP  RC] Already Connected\r\nERROR: Unknown Error\r\nUsage: P5 ", false);
			}
			if (_ap && _staleForAp && apStaleSockets && v != "0" && v != "10") {
				++apStaleRefusals;
				return answerIn(procMs, "[TCP  RC] Already Connected\r\nERROR: Unknown Error\r\nUsage: P5 ", false);
			}
			if (v == "0" && stopsLikeBoard) {
				for (int i = 0; i < 4; ++i)
					if (_s[i].st == MSock::Server || _s[i].st == MSock::ServerConn || _s[i].st == MSock::UdpServer) {
						_s[i].st = MSock::Idle; _s[i].rx.clear(); _s[i].peerClosed = false; _s[i].dgrams.clear();
					}
				answerIn(procMs, "[TCP TSK] Killed");
			} else if (v == "0" && s.st == MSock::UdpServer) {
				s.st = MSock::Idle; s.dgrams.clear();
				answerIn(procMs, "");
			} else if (v == "0") {
				if (s.st != MSock::Server && s.st != MSock::ServerConn) return error("no server");
				s.st = MSock::Idle; s.rx.clear(); s.peerClosed = false;
				answerIn(procMs, "");
			} else if (v == "10") {      // ST: end the client's connection, keep listening
				if (s.st != MSock::ServerConn && s.st != MSock::Server) return error("no server");
				s.st = MSock::Server; s.rx.clear(); s.peerClosed = false;
				++releases;
				_released = true;
				_releasedAt = _now + procMs;   // when the answer is ready
				answerIn(procMs, "");
			} else if (v == "1" || v == "11") {   // Zephyr's 1, ST's 11 ("multi accept"): the same here
				if (!_linked) return error("not linked");
				if (s.st != MSock::Idle && busyAlreadyConnected) {
					++busyRefusals;
					return answerIn(procMs, "[TCP  RC] Already Connected\r\nERROR: Unknown Error\r\nUsage: P5 ", false);
				}
				if (s.st != MSock::Idle) return error("socket busy");
				if (s.lport == 0) return error("no local port");
				const MSock::St want = s.type == 1 ? MSock::UdpServer : MSock::Server;
				for (int i = 0; i < 4; ++i)
					if (&_s[i] != &s && _s[i].st == want && _s[i].lport == s.lport) return error("port in use");
				if (want == MSock::UdpServer) {
					s.st = MSock::UdpServer;
					s.dgrams.clear();
					s.rip = IpAddress();
					s.rport = 0;
					s.peer = IpAddress();
					s.peerPort = 0;
					answerIn(procMs, "");
					return;
				}
				s.st = MSock::Server;
				++serverStartsSeen;
				s.dead = serverStarts > 0 && serverStartsSeen > serverStarts;
				answerIn(procMs, "");
			} else return error("P5");
		} else if (k == "P6") {
			if (v == "0") {
				if (s.st != MSock::Client && stopsLikeBoard) { answerIn(procMs, ""); return; }
				if (s.st != MSock::Client) return error("no client");
				s.st = MSock::Idle; s.rx.clear(); s.peerClosed = false;
				answerIn(procMs, "");
			} else if (v == "1") {
				if (!_linked || s.st != MSock::Idle) return error("can't");
				int found = -1;
				for (size_t i = 0; i < servers.size(); ++i)
					if (servers[i].ip == s.rip && servers[i].port == s.rport) found = static_cast<int>(i);
				if (found < 0) { answerIn(connectFailMs, "", false); return; }
				s.st = MSock::Client; s.server = found; s.peerClosed = false; s.rx.clear(); s.toPeer.clear();
				s.peer = s.rip; s.peerPort = s.rport;
				answerIn(connectMs, "");
			} else return error("P6");
		} else if (k == "P?") {
			const bool c = s.st == MSock::ServerConn || s.st == MSock::Client || (s.st == MSock::UdpServer && s.peerPort);
			char pb[16];
			std::snprintf(line, sizeof line, "0,%s,%u,%s,%u,%d,0,1,0,0", c ? s.peer.format(pb) : "0.0.0.0", s.lport,
			              _linked ? (_ap ? apIp : leaseIp).format(b) : "0.0.0.0", c ? s.peerPort : 0,
			              s.st == MSock::Server || s.st == MSock::ServerConn);
			answerIn(procMs, line);
		} else if (k == "R1") { if (!num(v, n) || n == 0 || n > 1460) return error("len"); cfg(_sel).r1 = n; answerIn(procMs, "");
		} else if (k == "R2") { if (!num(v, n)) return error("wait"); cfg(_sel).r2 = n; answerIn(procMs, "");
		} else if (k == "S2") { if (!num(v, n)) return error("wait"); cfg(_sel).s2 = n; answerIn(procMs, "");
		} else if (k == "R0") {
			if (cfg(_sel).r1 == 0) bad("R0 before R1");
			if (hang) return;
			_pendingDue = true;
			_pendingRead = true;
			_pendingSock = _sel;
			_pendingAt = _now + (hasData(_sel) ? procMs : std::max<uint32_t>(cfg(_sel).r2, 1));
		} else if (k == "S3") {
			if (v.size() != 4 || !num(v, n)) { bad("S3 not %04u"); return error("S3"); }
			if (rest.size() != n && !(rest.size() == n + 1 && rest.back() == 0x0A)) bad("S3 length");
			if (cfg(_sel).s2 == 0) bad("S3 before S2");
			if (s.st == MSock::UdpServer) {
				rest.resize(std::min<size_t>(rest.size(), n));
				const bool set = s.rport != 0 && !s.rip.isZero();
				if (!set && !s.peerPort) { answerIn(procMs, "-1"); return; }
				udpSent.push_back({set ? s.rip : s.peer, set ? s.rport : s.peerPort, rest});
				std::snprintf(line, sizeof line, "%u", n);
				answerIn(procMs, line);
				return;
			}
			if (!connected(_sel)) { answerIn(procMs, "-1"); return; }
			rest.resize(std::min<size_t>(rest.size(), n));
			s.toPeer.insert(s.toPeer.end(), rest.begin(), rest.end());
			if (s.st == MSock::Client && s.server >= 0) {
				Server& sv = servers[static_cast<size_t>(s.server)];
				sv.got.insert(sv.got.end(), rest.begin(), rest.end());
				if (sv.echo) s.rx.insert(s.rx.end(), rest.begin(), rest.end());
			}
			std::snprintf(line, sizeof line, "%u", n);
			answerIn(procMs, line);
		} else {
			error("unknown");
		}
	}

	uint32_t _now = 0;
	bool _released = false;              // the last command was P5=10
	uint32_t _releasedAt = 0;
	bool _ready = false, _inReset = false, _booting = true;   // powered: boots by itself
	uint32_t _bootAt = 0;
	uint32_t _rises = 0;
	Xfer _xfer = Xfer::None;
	bool _failed = false, _truncated = false;
	std::vector<uint8_t> _wbuf;
	uint8_t* _rbuf = nullptr;
	uint16_t _rmax = 0, _rlen = 0;
	std::vector<uint8_t> _answer;
	bool _pendingDue = false, _pendingRead = false;
	int _pendingSock = 0;
	uint32_t _pendingAt = 0;
	bool _cmdReadyDue = false;
	bool _dropDue = false;
	uint32_t _dropAt = 0;
	uint32_t _cmdReadyAt = 0;
	void (*_wake)(void*) = nullptr;
	void* _wakeCtx = nullptr;

	bool _linked = false;
	int _sel = 0;
	std::string _ssid, _pass;
	int _sec = 0, _dhcp = 1;
	bool _ap = false;
	bool _silent = false;
	bool _sockUsed = false;             // a P5 on a joined network since power-up
	bool _staleForAp = false;           // and CD since: an access point now refuses P5 (apStaleSockets)               // a0Silent: the A0 left unanswered until a reset
	std::string _apSsid, _apPass;
	int _apSec = 0, _apCh = 0;
	MSock _s[4];
	MSock _g;                            // R1/R2/S2 when not per socket
	bool _scanGap = false;
	bool _scanning = false;
	std::vector<std::string> _scanList;
	size_t _scanPos = 0;
	std::deque<std::string> _msgs;
	bool _aheadOk = false;
};
