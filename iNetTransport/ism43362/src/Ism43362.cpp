// Ism43362.cpp: the eS-WiFi driver's state machine. See Ism43362.h.
#include "Ism43362.h"
#include <string.h>
#include <initializer_list>

namespace eswifi {

namespace {

const char kOk[] = "\r\nOK\r\n> ";       // ST's AT_OK_STRING: every good answer ends so
const uint16_t kOkLen = sizeof(kOk) - 1;
const uint8_t kPad = 0x15;               // answers are padded with NAK
const int kSettingsFields = 32;         // C?: the most fields looked through for the address
const uint8_t kScanMaxSteps = 200;       // F0=2/MR answers at most in one scan (two a network on the board)

const void* findBytes(const void* hay, size_t n, const char* needle) {
	const size_t m = strlen(needle);
	if (m == 0 || n < m) return nullptr;
	const uint8_t* h = static_cast<const uint8_t*>(hay);
	for (size_t i = 0; i + m <= n; ++i)
		if (memcmp(h + i, needle, m) == 0) return h + i;
	return nullptr;
}

// An unsigned decimal at s; false if none.
bool parseU(const char* s, uint32_t& v) {
	if (*s < '0' || *s > '9') return false;
	v = 0;
	while (*s >= '0' && *s <= '9') v = v * 10 + static_cast<uint32_t>(*s++ - '0');
	return true;
}

// Field n counted from the end (1 = the last) of a comma-separated line:
// an SSID or passphrase early in the line may hold commas, numbers late
// in it don't. Copied to out (cut at cap - 1).
bool fieldFromEnd(const char* s, int n, char* out, size_t cap) {
	const char* end = s + strlen(s);
	const char* e = end;
	for (int k = 1;; ++k) {
		const char* b = e;
		while (b > s && b[-1] != ',') --b;
		if (k == n) {
			size_t len = static_cast<size_t>(e - b);
			if (len >= cap) len = cap - 1;
			memcpy(out, b, len);
			out[len] = 0;
			return true;
		}
		if (b == s) return false;
		e = b - 1;
	}
}

// The "[JOIN   ] SSID,ip,0,0" line of C0's or A0's answer (Zephyr's
// comment; ST's ActivateAP reads A0's so): the address third from the end,
// since the SSID may hold commas. Without such a line, the whole body (C0's
// has nothing else in it).
bool joinAddress(const char* body, size_t n, IpAddress& ip) {
	const char* j = static_cast<const char*>(findBytes(body, n, "[JOIN"));
	const char* b = j ? j : body;
	size_t len = 0;
	while (b + len < body + n && b[len] != '\r' && b[len] != '\n') ++len;
	if (!j) len = n;
	char line[128];
	if (len >= sizeof line) return false;
	memcpy(line, b, len);
	line[len] = 0;
	char f[16];
	return fieldFromEnd(line, 3, f, sizeof(f)) && IpAddress::parse(f, ip) && !ip.isZero();
}

// Where field n counted from the end (1 = the last) starts; nullptr if
// there are fewer fields.
const char* fieldFromEndAt(const char* s, int n) {
	const char* e = s + strlen(s);
	for (int k = 1;; ++k) {
		const char* b = e;
		while (b > s && b[-1] != ',') --b;
		if (k == n) return b;
		if (b == s) return nullptr;
		e = b - 1;
	}
}

// A0's answer once its setup page joined a network: the "[JOIN   ]" line's
// SSID and address. The board's module (C3.5.2.7) gave C0's form,
// "[JOIN   ] SSID,ip,0,0"; Inventek's manual shows "[JOIN ] SSID" and
// "[DHCP ] ip" on two lines: both are read.
bool pageJoin(const char* body, size_t n, char* ssid, size_t cap, IpAddress& ip) {
	const char* end = body + n;
	const char* j = static_cast<const char*>(findBytes(body, n, "[JOIN"));
	if (j == nullptr) return false;
	const char* b = j;
	while (b < end && *b != ']') ++b;
	if (b == end) return false;
	++b;
	while (b < end && *b == ' ') ++b;
	size_t len = 0;
	while (b + len < end && b[len] != '\r' && b[len] != '\n') ++len;
	char line[128];
	if (len == 0 || len >= sizeof line) return false;
	memcpy(line, b, len);
	line[len] = 0;
	char f[16];
	if (fieldFromEnd(line, 3, f, sizeof(f)) && IpAddress::parse(f, ip) && !ip.isZero()) {
		const char* ipAt = fieldFromEndAt(line, 3);
		len = static_cast<size_t>(ipAt - 1 - line);
	} else {
		const char* d = static_cast<const char*>(findBytes(body, n, "[DHCP"));
		if (d == nullptr) return false;
		while (d < end && *d != ']') ++d;
		if (d == end) return false;
		++d;
		while (d < end && *d == ' ') ++d;
		size_t k = 0;
		while (d + k < end && k < sizeof(f) - 1 && ((d[k] >= '0' && d[k] <= '9') || d[k] == '.')) { f[k] = d[k]; ++k; }
		f[k] = 0;
		if (!IpAddress::parse(f, ip) || ip.isZero()) return false;
	}
	if (len == 0 || len >= cap) return false;
	memcpy(ssid, line, len);
	ssid[len] = 0;
	return true;
}

// Field i (0-based) of a comma-separated line, copied to out; false if none.
bool fieldAt(const char* s, int i, char* out, size_t cap) {
	for (int k = 0; k < i; ++k) {
		s = strchr(s, ',');
		if (s == nullptr) return false;
		++s;
	}
	size_t len = strcspn(s, ",\r\n");
	if (len >= cap) return false;
	memcpy(out, s, len);
	out[len] = 0;
	return true;
}

// "[AP DHCP]" messages in a text: the module's DHCP gave a phone an address
// (ST's ES_WIFI_WaitAPStateChange).
uint32_t countApDhcp(const char* t, size_t n) {
	uint32_t c = 0;
	const char* end = t + n;
	while (t < end) {
		const char* a = static_cast<const char*>(findBytes(t, static_cast<size_t>(end - t), "[AP DHCP]"));
		if (a == nullptr) break;
		++c;
		t = a + 9;
	}
	return c;
}

} // namespace

void Ism43362::wakeThunk(void* ctx) {
	Ism43362* self = static_cast<Ism43362*>(ctx);
	if (self->_host) self->_host->wakeFromIsr();
}

void Ism43362::attach(iNetDeviceHost& host) {
	_host = &host;
	_bus.esSetWake(&Ism43362::wakeThunk, this);
}

Stats Ism43362::stats() const {
	Stats s;
	s.commands = _stCommands.load(std::memory_order_relaxed);
	s.errors = _stErrors.load(std::memory_order_relaxed);
	s.timeouts = _stTimeouts.load(std::memory_order_relaxed);
	s.restarts = _stRestarts.load(std::memory_order_relaxed);
	s.joins = _stJoins.load(std::memory_order_relaxed);
	s.linkLosses = _stLinkLosses.load(std::memory_order_relaxed);
	s.rxBytes = _stRx.load(std::memory_order_relaxed);
	s.txBytes = _stTx.load(std::memory_order_relaxed);
	s.relistens = _stRelistens.load(std::memory_order_relaxed);
	s.cleanups = _stCleanups.load(std::memory_order_relaxed);
	s.staleResets = _stStaleResets.load(std::memory_order_relaxed);
	s.doubleClaims = _stDoubleClaims.load(std::memory_order_relaxed);
	s.alreadyRefused = _stAlreadyRefused.load(std::memory_order_relaxed);
	s.joinsKept = _stJoinsKept.load(std::memory_order_relaxed);
	s.joinResets = _stJoinResets.load(std::memory_order_relaxed);
	s.peerPolls = _stPeerPolls.load(std::memory_order_relaxed);
	s.peerOnAccept = _stPeerOnAccept.load(std::memory_order_relaxed);
	s.acceptsInMr = _stAcceptsInMr.load(std::memory_order_relaxed);
	s.acceptsAhead = _stAcceptsAhead.load(std::memory_order_relaxed);
	s.apAssigned = _stApAssigned.load(std::memory_order_relaxed);
	s.udpIn = _stUdpIn.load(std::memory_order_relaxed);
	s.udpOut = _stUdpOut.load(std::memory_order_relaxed);
	s.udpDropped = _stUdpDropped.load(std::memory_order_relaxed);
	s.udpStarts = _stUdpStarts.load(std::memory_order_relaxed);
	s.provisioned = _stProvisioned.load(std::memory_order_relaxed);
	return s;
}

// --- requests from the interface --------------------------------------------

void Ism43362::configure(const NetConfig& cfg) {
	if (!cfg.dhcp) {   // no static address command known (see the header)
		emitDev(DeviceEvent::Failed);
		return;
	}
	if (_configured) {
		loseLink(false);
		dropSockets(SocketEvent::Failed);
	}
	_configured = true;
	_restartReq = true;
}

void Ism43362::join(const char* ssid, const char* passphrase) {
	if (ssid == nullptr || ssid[0] == 0) return;   // the module refuses C1 without one (seen on the board)
	if (passphrase == nullptr) passphrase = "";
	// The network already joined, as a station: nothing to send. LinkUp again
	// so a caller waiting on the link (xWifi::join()) has its answer. On the
	// board (2026-12-17) `wifi join` of the joined network went CD, C0, and
	// every server start was then refused "Already Connected" until the
	// module was reset (the refusal window).
	if (!_apMode && _wantJoin && _linkUp && !_joining && !_leaveReq && !_resetToJoin &&
	    strncmp(_ssid, ssid, sizeof(_ssid) - 1) == 0 && strlen(ssid) < sizeof(_ssid) &&
	    strncmp(_pass, passphrase, sizeof(_pass) - 1) == 0 && strlen(passphrase) < sizeof(_pass)) {
		++_stJoinsKept;
		_reportJoinFail = false;
		emitDev(DeviceEvent::LinkUp);
		return;
	}
	const bool another = _apMode || strncmp(_ssid, ssid, sizeof(_ssid) - 1) != 0;
	strncpy(_ssid, ssid ? ssid : "", sizeof(_ssid) - 1);
	_ssid[sizeof(_ssid) - 1] = 0;
	strncpy(_pass, passphrase ? passphrase : "", sizeof(_pass) - 1);
	_pass[sizeof(_pass) - 1] = 0;
	_apMode = false;
	_wantJoin = true;
	_reportJoinFail = true;
	if (another && (_linkUp || _joining || _usedSinceReset)) {
		// Another network (or out of the access point) on a module that has
		// joined or run sockets: out of it by a module reset, as into the
		// access point (CD left servers the module refused to start again).
		_resetToJoin = true;
		_leaveReq = true;
	} else if (_linkUp || _joining) {
		_leaveReq = true;   // the same network, new passphrase or a join under way: CD, then join
	} else {
		_joinNow = true;
		_joinAsap = true;
	}
}

bool Ism43362::startAccessPoint(const char* ssid, const char* passphrase, uint8_t channel) {
	if (ssid == nullptr || passphrase == nullptr) return false;
	const size_t n = strlen(ssid), m = strlen(passphrase);
	if (n == 0 || n > 32 || (m != 0 && (m < 8 || m > 63)) || channel < 1 || channel > 13) return false;
	for (size_t i = 0; i < n; ++i)
		if (ssid[i] < 0x20 || ssid[i] == 0x7F) return false;   // the command ends at '\r'
	for (size_t i = 0; i < m; ++i)
		if (passphrase[i] < 0x20 || passphrase[i] > 0x7E) return false;   // WPA2: printable ASCII
	memcpy(_ssid, ssid, n + 1);
	memcpy(_pass, passphrase, m + 1);
	_apMode = true;
	_apChannel = channel;
	_wantJoin = true;
	_reportJoinFail = true;
	if (_linkUp || _joining || _usedSinceReset) {
		_leaveReq = true;   // out of what runs now by a module reset (nextStep)
	} else {
		_joinNow = true;
		_joinAsap = true;
	}
	return true;
}

// C2's and A2's text is a passphrase: never shown to a tap.
bool Ism43362::secretCmd() const {
	return _txLen >= 3 && (memcmp(_tx, "C2=", 3) == 0 || memcmp(_tx, "A2=", 3) == 0);
}

// C?'s answer after A0's page joined a network, the address field k from
// the end: SSID, passphrase, security, DHCP, IP version, address, ... The
// SSID is the [JOIN] line's, so the passphrase is what lies between it and
// the security field (either may hold commas). Kept for rejoins and handed
// to Param::provisioned; nothing if the line doesn't start with the SSID.
void Ism43362::pageSettings(int k) {
	const char* b = _body;
	while (*b == '\r' || *b == '\n' || *b == ' ') ++b;
	const char* secAt = fieldFromEndAt(b, k + 3);
	const size_t ns = strlen(_ssid);
	if (secAt == nullptr || secAt - b < static_cast<ptrdiff_t>(ns + 2) || memcmp(b, _ssid, ns) != 0 || b[ns] != ',') return;
	const size_t np = static_cast<size_t>(secAt - 1 - (b + ns + 1));
	if (np >= sizeof(_pass)) return;
	memcpy(_pass, b + ns + 1, np);
	_pass[np] = 0;
	char f[8];
	uint32_t sec = 0;
	if (!fieldFromEnd(b, k + 3, f, sizeof(f)) || !parseU(f, sec) || sec > 255) sec = _pass[0] ? 4 : 0;
	++_stProvisioned;
	if (_p.provisioned) _p.provisioned(_p.provisionedCtx, _ssid, _pass, static_cast<uint8_t>(sec));
}

void Ism43362::leave() {
	_wantJoin = false;
	_joinNow = false;
	_resetToJoin = false;   // leaving: CD as before
	_leaveReq = true;
}

bool Ism43362::scan(WifiNetwork* out, uint8_t max) {
	if (!_ready || _scanReq || _scanBusy || out == nullptr || max == 0) return false;
	_scanOut = out;
	_scanMax = max;
	_scanCount = 0;
	_scanSteps = 0;
	_scanNext = false;
	_scanReq = true;
	return true;
}

// ST's ES_WIFI_ListAccessPoints: F0=2 and MR from firmware 3.5.2.5 (its
// UPDATED_SCAN_PARAMETERS_FW_REV), the version read from I?'s field as ST's
// AT_ParseFWRev does ("C3.5.2.5.STM": the first character skipped).
bool Ism43362::scanEach() const {
	if (_p.scanMode == 1) return false;
	if (_p.scanMode == 2) return true;
	uint32_t v[4] = {0, 0, 0, 0};
	const char* c = _fw[0] ? _fw + 1 : _fw;
	for (int i = 0; i < 4 && *c; ++i) {
		parseU(c, v[i]);
		while (*c && *c != '.') ++c;
		if (*c == '.') ++c;
	}
	const uint32_t n = (v[0] & 0xFF) << 24 | (v[1] & 0xFF) << 16 | (v[2] & 0xFF) << 8 | (v[3] & 0xFF);
	return n >= 0x03050205u;
}

void Ism43362::addNetwork(WifiNetwork* out, uint8_t max, uint8_t& count, const WifiNetwork& n) {
	uint8_t at = count;
	while (at > 0 && out[at - 1].rssi < n.rssi) --at;   // strongest first; equals keep their order
	if (at >= max) return;                               // weaker than all kept
	const uint8_t last = count < max ? count : static_cast<uint8_t>(max - 1);
	for (uint8_t i = last; i > at; --i) out[i] = out[i - 1];
	out[at] = n;
	if (count < max) ++count;
}

// One line of F0's answer: #001,"SSID",MAC,RSSI,rate,type,security,band,channel.
// The fields after the SSID are taken from the end, so commas or quotes in
// the SSID can't shift them. Hidden networks (no SSID) and lines that don't
// parse are left out.
void Ism43362::scanLine(const char* line, size_t len) {
	// The board's module (2026-12-08) wraps each line as an asynchronous
	// message: "[SOMA]#001,...,2.4GHz,1[EOMA]". ST's code doesn't show it.
	static const char kSoma[] = "[SOMA]";
	static const char kEoma[] = "[EOMA]";
	const size_t somaLen = sizeof(kSoma) - 1, eomaLen = sizeof(kEoma) - 1;
	if (len >= somaLen && memcmp(line, kSoma, somaLen) == 0) { line += somaLen; len -= somaLen; }
	if (len >= eomaLen && memcmp(line + len - eomaLen, kEoma, eomaLen) == 0) len -= eomaLen;
	if (len < 2 || line[0] != '#' || _scanOut == nullptr) return;
	char b[160];
	if (len >= sizeof b) return;
	memcpy(b, line, len);
	b[len] = 0;
	char* f[7];   // from the end: channel, band, security, type, rate, RSSI, MAC; each NUL-ended
	char* e = b + len;
	for (int k = 0; k < 7; ++k) {
		char* c = e;
		while (c > b && c[-1] != ',') --c;
		if (c == b) return;
		f[k] = c;
		c[-1] = 0;
		e = c - 1;
	}
	char* name = strchr(b, ',');   // after the index
	if (name == nullptr) return;
	++name;
	size_t n = strlen(name);
	if (n >= 2 && name[0] == '"' && name[n - 1] == '"') { ++name; n -= 2; }
	if (n == 0 || n > 32) return;
	WifiNetwork w;
	memcpy(w.ssid, name, n);
	w.ssid[n] = 0;
	if (!parseMac(f[6], w.bssid)) return;
	const char* r = f[5];
	const bool neg = *r == '-';
	uint32_t v = 0;
	if (!parseU(neg ? r + 1 : r, v) || v > 127) return;
	w.rssi = static_cast<int8_t>(neg ? -static_cast<int32_t>(v) : static_cast<int32_t>(v));
	uint32_t ch = 0;
	if (!parseU(f[0], ch) || ch > 255) return;
	w.channel = static_cast<uint8_t>(ch);
	const char* sec = f[2];   // ST's ParseSecurity, WPA3 added (general knowledge)
	if (strstr(sec, "WPA3")) w.security = WifiSecurity::Wpa3;
	else if (strstr(sec, "WPA WPA2")) w.security = WifiSecurity::WpaWpa2;
	else if (strstr(sec, "WPA2")) w.security = WifiSecurity::Wpa2;
	else if (strstr(sec, "WPA")) w.security = WifiSecurity::Wpa;
	else if (strstr(sec, "WEP")) w.security = WifiSecurity::Wep;
	else if (strstr(sec, "Open")) w.security = WifiSecurity::Open;
	else w.security = WifiSecurity::Unknown;
	addNetwork(_scanOut, _scanMax, _scanCount, w);
}

// Each "\r\n"-separated line of the answer's body (the last only if
// lastWhole: an answer cut at the buffer ends in part of one). A line left
// with a stray line feed or carriage return at either end is trimmed.
void Ism43362::scanLines(bool lastWhole) {
	const char* p = _body;
	const char* end = _body + _bodyLen;
	while (p < end) {
		const char* nl = static_cast<const char*>(findBytes(p, static_cast<size_t>(end - p), "\r\n"));
		if (nl == nullptr && !lastWhole) break;
		const char* e = nl ? nl : end;
		const char* b = p;
		while (b < e && (*b == '\n' || *b == '\r')) ++b;
		while (e > b && (e[-1] == '\n' || e[-1] == '\r')) --e;
		scanLine(b, static_cast<size_t>(e - b));
		if (nl == nullptr) break;
		p = nl + 2;
	}
}

void Ism43362::scanDone(int count) {
	_scanReq = _scanBusy = _scanNext = false;
	_scanOut = nullptr;
	if (_host) _host->scanned(count);
}

bool Ism43362::resolve(const char* name) {
	if (!_configured || name == nullptr) return false;
	const size_t n = strlen(name);
	if (n == 0 || n >= sizeof(_dnsName)) return false;
	memcpy(_dnsName, name, n + 1);
	_dnsReq = true;
	return true;
}

bool Ism43362::connect(uint8_t s, const IpAddress& ip, uint16_t port, uint16_t localPort) {
	if (s >= kSockets || !_configured || port == 0) return false;
	Sock& k = _s[s];
	k.req = true;
	k.want = Sock::Established;
	k.ip = ip;
	k.port = port;
	k.localPort = localPort;
	k.step = 0;
	k.closeEv = SocketEvent::Closed;
	++k.gen;
	return true;
}

bool Ism43362::listen(uint8_t s, uint16_t port) {
	if (s >= kSockets || !_configured || port == 0) return false;
	Sock& k = _s[s];
	k.req = true;
	k.want = Sock::Listening;
	k.localPort = port;
	k.step = 0;
	k.closeEv = SocketEvent::Closed;
	++k.gen;
	return true;
}

void Ism43362::close(uint8_t s) {
	if (s >= kSockets) return;
	Sock& k = _s[s];
	k.req = true;
	k.want = Sock::Closed;
	k.step = 0;
	k.closeEv = SocketEvent::Closed;
	++k.gen;
}

// --- poll ---------------------------------------------------------------------

uint32_t Ism43362::poll(uint32_t nowMs) {
	_nowMs = nowMs;
	if (_restartReq) {
		_restartReq = false;
		startReset(nowMs);
	}
	if (_joinAsap) {
		_joinAsap = false;
		_nextJoin = nowMs;
	}
	switch (_state) {
	case State::Unconfigured:
		return 1000;
	case State::ResetHold:
		if (nowMs - _since < _p.resetHoldMs) return _p.resetHoldMs - (nowMs - _since);
		_bus.esReset(false);
		_state = State::ResetWait;
		_since = nowMs;
		return _p.resetWaitMs;
	case State::ResetWait:
		if (nowMs - _since < _p.resetWaitMs) return _p.resetWaitMs - (nowMs - _since);
		// The prompt: a read with no command before it, as Zephyr's reset does.
		_txLen = 0;
		command(Op::Prompt, _p.promptTimeoutMs, nowMs);
		return 0;
	case State::Command:
		return runCommand(nowMs);
	case State::Idle:
		return idle(nowMs);
	case State::Backoff:
		if (nowMs - _since < _p.restartBackoffMs) return _p.restartBackoffMs - (nowMs - _since);
		startReset(nowMs);
		return 0;
	}
	return 100;
}

void Ism43362::startReset(uint32_t nowMs) {
	_bus.esReset(true);
	_state = State::ResetHold;
	_since = nowMs;
	_ready = false;
	_initStep = 0;
	_sel = -1;
	_r1 = 0;
	_r2 = _s2 = 0xFFFF;
	for (uint8_t i = 0; i < kSockets; ++i) {
		_s[i].r1 = 0;
		_s[i].r2 = _s[i].s2 = 0xFFFF;
		_s[i].peerHeld = false;   // a reset ends every connection
	}
	_op = Op::None;
	_udp = Udp();   // nothing runs on a module just reset
	_usedSinceReset = false;
	_resetToJoin = false;   // done: the module is reset
	memset(_alreadyRefused, 0, sizeof _alreadyRefused);
	_refusedInWindow = 0;
}

// --- the command engine ---------------------------------------------------------

void Ism43362::put(const char* t) {
	while (*t && _txLen < kTxBuf) _tx[_txLen++] = static_cast<uint8_t>(*t++);
}

void Ism43362::putU(uint32_t v) {
	char b[11];
	int n = 0;
	do { b[n++] = static_cast<char>('0' + v % 10); v /= 10; } while (v);
	while (n && _txLen < kTxBuf) _tx[_txLen++] = static_cast<uint8_t>(b[--n]);
}

void Ism43362::putIp(const IpAddress& ip) {
	char b[16];
	put(ip.format(b));
}

bool Ism43362::command(Op op, uint32_t timeoutMs, uint32_t nowMs) {
	if (_txLen & 1) _tx[_txLen++] = 0x0A;   // even, padded with line feed (ST, Zephyr)
	if (op != Op::Messages && op != Op::Select) _msgFresh = false;   // the next P? needs its own MR
	if (op == Op::Join || (_txLen >= 2 && _tx[0] == 'P')) _usedSinceReset = true;
	_op = op;
	_phase = Phase::WaitReady;
	_cmdStart = nowMs;
	_cmdTimeout = timeoutMs;
	_state = State::Command;
	++_stCommands;
	return true;
}

bool Ism43362::text(Op op, uint32_t timeoutMs, uint32_t nowMs, const char* t) {
	_txLen = 0;
	put(t);
	return command(op, timeoutMs, nowMs);
}

uint32_t Ism43362::waitFor(uint32_t nowMs, uint32_t start, uint32_t limit) const {
	if (!_p.readyIrq) return 1;
	const uint32_t gone = nowMs - start;
	return gone >= limit ? 0 : limit - gone;
}

uint32_t Ism43362::runCommand(uint32_t nowMs) {
	switch (_phase) {
	case Phase::WaitReady: {
		if (_settling) {   // after a P5=10: the module may be taking a waiting connection
			const int32_t left = static_cast<int32_t>(_settleUntil - nowMs);
			if (left > 0) {
				_cmdStart = nowMs;   // the settle isn't READY's time
				return _p.readyIrq ? static_cast<uint32_t>(left) : 1;
			}
			_settling = false;
			_cmdStart = nowMs;
		}
		const uint32_t limit = _op == Op::Prompt ? _p.promptTimeoutMs : _p.readyTimeoutMs;
		if (!_bus.esReady()) {
			if (nowMs - _cmdStart >= limit) return fault(nowMs, true);
			return waitFor(nowMs, _cmdStart, limit);
		}
		if (_txLen == 0) {   // the prompt after a reset: read it
			if (!_bus.esBeginRead(_rx, kRxBuf)) return fault(nowMs, false);
			_phase = Phase::Reading;
			return 0;
		}
		_rises = _bus.esReadyRises();
		if (!_bus.esBeginWrite(_tx, _txLen)) return fault(nowMs, false);
		_phase = Phase::Writing;
		_cmdStart = nowMs;
		return 0;
	}
	case Phase::Writing:
		if (_bus.esBusy()) {
			if (nowMs - _cmdStart >= _p.readyTimeoutMs) return fault(nowMs, true);
			return waitFor(nowMs, _cmdStart, _p.readyTimeoutMs);
		}
		if (_bus.esFailed()) return fault(nowMs, false);
		_phase = Phase::WaitAnswer;
		_cmdStart = nowMs;
		return 0;
	case Phase::WaitAnswer:
		// READY must have fallen and risen again since the command went:
		// a level still high from before isn't the answer.
		if (_bus.esReadyRises() != _rises && _bus.esReady()) {
			if (_p.slowAnswerMs && _p.faultTap && nowMs - _cmdStart > _p.slowAnswerMs) {
				uint16_t n = 0;
				while (n < _txLen && _tx[n] != '\r') ++n;
				if (n > 3 && secretCmd()) n = 3;   // never the passphrase
				Fault f;
				f.cmd = reinterpret_cast<const char*>(_tx);
				f.cmdLen = n;
				f.step = "answer";
				f.timeout = false;
				f.ms = nowMs - _cmdStart;
				f.reset = false;
				f.ready = true;
				f.rises = _bus.esReadyRises() - _rises;
				_p.faultTap(_p.faultCtx, f);
			}
			if (!_bus.esBeginRead(_rx, kRxBuf)) return fault(nowMs, false);
			_phase = Phase::Reading;
			_cmdStart = nowMs;
			return 0;
		}
		if (nowMs - _cmdStart >= _cmdTimeout) return fault(nowMs, true);
		return waitFor(nowMs, _cmdStart, _cmdTimeout);
	case Phase::Reading: {
		if (_bus.esBusy()) {
			if (nowMs - _cmdStart >= _p.readyTimeoutMs) return fault(nowMs, true);
			return waitFor(nowMs, _cmdStart, _p.readyTimeoutMs);
		}
		// F0's answer may be longer than the buffer: the whole lines read count.
		if (_bus.esFailed() || (_bus.esReadTruncated() && _op != Op::ScanAll)) return fault(nowMs, false);
		_rxLen = _bus.esReadLength();
		if (_rxLen > kRxBuf) _rxLen = kRxBuf;
		const Res r = classify();
		if (_p.answerTap) {
			uint16_t n = 0;
			while (n < _txLen && _tx[n] != '\r') ++n;
			// The passphrase never goes to the tap: C2's and A2's command is cut
			// after "C2="/"A2=", and its answer's body left out (the module
			// might repeat it).
			const bool secret = _op == Op::SetPass || secretCmd();
			Answer a;
			a.cmd = reinterpret_cast<const char*>(_tx);
			a.cmdLen = secret && n > 3 ? 3 : n;
			a.body = secret ? "" : _body;
			a.bodyLen = secret ? 0 : _bodyLen;
			a.result = r == Res::Ok ? 0 : r == Res::Error ? 1 : 2;
			a.scan = _op == Op::ScanAll || _op == Op::ScanFirst || _op == Op::ScanNext;
			if (!secret && _msg != nullptr) {
				a.msg = _msg;
				a.msgLen = _msgLen;
			}
			_p.answerTap(_p.answerCtx, a);
		}
		_state = State::Idle;
		finish(r, nowMs);
		return 0;
	}
	}
	return 0;
}

// Ok: ends "\r\nOK\r\n> " (after the 0x15 padding); the body is what's
// between the leading "\r\n" and that. Error: "ERROR" anywhere else. Other:
// neither (R0 on a closed connection; the prompt).
// On the board (2026-12-08) messages waiting for MR came ahead of other
// answers ("[SOMA][TCP SVR] Accepted 192.168.1.216:80[EOMA]\r\n\r\n" then
// P?'s fields; a CS answer read so lost the link). They are taken off the
// body here and looked at in finish(). MR's and a scan's answers are made of
// them, so those are left alone.
void Ism43362::stripMessages() {
	_msg = nullptr;
	_msgLen = 0;
	if (_op == Op::Messages || _op == Op::ScanAll || _op == Op::ScanFirst || _op == Op::ScanNext || _op == Op::Read ||
	    _op == Op::Send || _op == Op::Prompt)
		return;   // R0's body is the connection's data
	const char* p = _body;
	const char* end = _body + _bodyLen;
	while (end - p >= 6 && memcmp(p, "[SOMA]", 6) == 0) {
		const char* e = static_cast<const char*>(findBytes(p, static_cast<size_t>(end - p), "[EOMA]"));
		if (e == nullptr) break;
		if (_msg == nullptr) _msg = p;
		p = e + 6;
		_msgLen = static_cast<uint16_t>(p - _msg);
		while (p < end && (*p == '\r' || *p == '\n')) ++p;
	}
	if (_msg == nullptr) return;
	_bodyLen = static_cast<uint16_t>(end - p);
	_body = const_cast<char*>(p);
}

Ism43362::Res Ism43362::classify() {
	uint16_t n = _rxLen;
	while (n && _rx[n - 1] == kPad) --n;
	uint16_t b = 0;
	while (b < n && _rx[b] == kPad) ++b;
	_rx[n] = 0;
	char* t = reinterpret_cast<char*>(_rx) + b;
	const uint16_t len = static_cast<uint16_t>(n - b);
	char* body = t;
	if (len >= 2 && t[0] == '\r' && t[1] == '\n') body += 2;
	if (len >= kOkLen && memcmp(t + len - kOkLen, kOk, kOkLen) == 0) {
		char* end = t + len - kOkLen;   // "\r\nOK\r\n> " starts here
		if (body > end) body = end;     // an empty body: the leading "\r\n" was OK's own
		*end = 0;
		_body = body;
		_bodyLen = static_cast<uint16_t>(end - body);
		stripMessages();
		return Res::Ok;
	}
	_body = body;
	_bodyLen = static_cast<uint16_t>(t + len - body);
	stripMessages();
	if (findBytes(_body, _bodyLen, "ERROR")) {
		++_stErrors;
		return Res::Error;
	}
	return Res::Other;
}

uint32_t Ism43362::fault(uint32_t nowMs, bool timeout, const char* step) {
	if (_p.faultTap) {
		uint16_t n = 0;
		while (n < _txLen && _tx[n] != '\r') ++n;   // the prompt has none (_txLen 0)
		if (n > 3 && secretCmd()) n = 3;   // never the passphrase
		Fault f;
		f.cmd = reinterpret_cast<const char*>(_tx);
		f.cmdLen = n;
		f.step = step != nullptr ? step
		       : _phase == Phase::WaitReady ? "ready" : _phase == Phase::Writing ? "write"
		       : _phase == Phase::WaitAnswer ? "answer" : "read";
		f.timeout = timeout;
		f.ms = nowMs - _cmdStart;
		f.ready = _bus.esReady();
		f.rises = _phase == Phase::WaitAnswer || _phase == Phase::Reading ? _bus.esReadyRises() - _rises : 0;
		_p.faultTap(_p.faultCtx, f);
	}
	if (timeout) ++_stTimeouts;
	++_stRestarts;
	_op = Op::None;
	_ready = false;
	_joining = false;
	_settling = false;
	_msgFresh = false;
	_msgSeen = false;
	loseLink(false);
	dropSockets(SocketEvent::Failed);
	clearLeftovers();   // the reset clears the module
	udpOff(false, nowMs);
	_udp.stopFirst = false;   // the reset clears it
	if (_dnsBusy) {
		_dnsBusy = false;
		if (_host) _host->resolved(false, IpAddress());
	}
	if (_scanReq || _scanBusy) scanDone(-1);
	if (_wantJoin) {
		_joinNow = true;
		_nextJoin = nowMs;
	}
	_bus.esReset(true);
	_state = State::Backoff;
	_since = nowMs;
	emitDev(DeviceEvent::Failed);
	return _p.restartBackoffMs;
}

// The board (C3.5.2.7, 2026-12-14): after a CS misread, C0 "Already
// connected!", CD and C0, every P5=1 and P5=11 was answered "[TCP  RC]
// Already Connected" for good; the P5=0 sent between them didn't clear it,
// as on the access point (2026-12-08), and the web server never came back.
// A reset does clear it (the access point's case). The first refusal still
// gets the P5=0 and a retry; Param::staleStartResets in a row reset the
// module, reported to faultTap as step "answer (Already Connected)".
bool Ism43362::startRefused(uint8_t sock, uint32_t nowMs) {
	if (findBytes(_body, _bodyLen, "Already Connected") == nullptr) return false;
	++_stAlreadyRefused;
	// In C6.2.1.11's code (Ghidra) this answer means the selected socket's
	// slot is in use, and every P5/P6 acts on the socket P0 last selected:
	// if the module's selection isn't the driver's, the start went to another
	// socket. The next command sends P0 again.
	_sel = -1;
	bool reset = false;
	if (_p.staleStartResets != 0 && sock < kSockets && ++_alreadyRefused[sock] >= _p.staleStartResets) reset = true;
	if (_p.staleWindowCount != 0) {
		if (_refusedInWindow == 0 || nowMs - _refusedWindowStart >= _p.staleWindowMs) {
			_refusedWindowStart = nowMs;
			_refusedInWindow = 0;
		}
		if (++_refusedInWindow >= _p.staleWindowCount) reset = true;
	}
	if (!reset) return false;
	memset(_alreadyRefused, 0, sizeof _alreadyRefused);
	_refusedInWindow = 0;
	++_stStaleResets;
	fault(nowMs, false, "answer (Already Connected)");
	return true;
}

// --- answers ------------------------------------------------------------------------

void Ism43362::finish(Res r, uint32_t nowMs) {
	const Op op = _op;
	_op = Op::None;
	const int8_t si = _opSock;
	_opSock = -1;
	Sock* k = si >= 0 ? &_s[si] : nullptr;
	const bool sameReq = k && k->gen == _opGen;
	if (_msg != nullptr) {
		_stAcceptsAhead.fetch_add(markAccepted(_msg, _msgLen, nowMs), std::memory_order_relaxed);
		_stApAssigned += countApDhcp(_msg, _msgLen);
	}
	if (_p.responder && si == static_cast<int8_t>(kUdpSock)) {   // the responder's socket: never the host's
		finishUdp(op, r, nowMs);
		return;
	}

	switch (op) {
	case Op::None:
		break;

	case Op::UdpSetup: case Op::UdpRead: case Op::UdpPeer:   // the responder's socket's: finishUdp() above
	case Op::UdpSetPort: case Op::UdpSetIp: case Op::UdpSend:
		break;

	case Op::Prompt:
		if (!findBytes(_rx, _rxLen, "> ")) { fault(nowMs, false); return; }
		_initStep = 0;
		break;

	case Op::Info: {
		if (r != Res::Ok) { fault(nowMs, false); return; }
		// I?: product ID, firmware, API, stack, RTOS, CPU clock, name (ST's AT_ParseInfo)
		const char* c = strchr(_body, ',');
		size_t len = 0;
		if (c) {
			const char* e = strchr(c + 1, ',');
			len = e ? static_cast<size_t>(e - c - 1) : strlen(c + 1);
			if (len >= sizeof(_fw)) len = sizeof(_fw) - 1;
			memcpy(_fw, c + 1, len);
		}
		_fw[len] = 0;
		_initStep = 1;
		break;
	}

	case Op::Mac:
		if (r != Res::Ok || !parseMac(_body, _mac)) { fault(nowMs, false); return; }
		_ready = true;
		emitDev(DeviceEvent::Ready);
		if (_wantJoin) { _joinNow = true; _nextJoin = nowMs; }
		break;

	case Op::SetSsid: case Op::SetPass: case Op::SetSec: case Op::SetDhcp: case Op::ApAddress:
		if (r != Res::Ok) { joinFailed(nowMs); return; }
		++_joinStep;
		break;

	case Op::Join: {
		if (r != Res::Ok && findBytes(_body, _bodyLen, "Already connected") != nullptr) {
			// The module is still joined (the driver thought the link lost):
			// leave with CD, then join again at once.
			_staleJoin = true;
			_leaveReq = true;
			return;
		}
		if (r != Res::Ok) { joinFailed(nowMs); return; }
		IpAddress ip;
		if (!joinAddress(_body, _bodyLen, ip)) {
			joinFailed(nowMs);
			return;
		}
		_net = NetConfig();
		_net.dhcp = true;
		_net.mac = _mac;
		_net.ip = ip;
		++_joinStep;
		break;
	}

	case Op::Settings: {
		// C?: SSID, passphrase, security, DHCP, IP version, IP, mask,
		// gateway, DNS1, DNS2, then more (ST's AT_ParseConnSettings reads 12
		// fields: retries, autoconnect). The SSID and passphrase may hold
		// commas and the real module's count after DNS2 isn't known (fixed
		// counts from the end took DNS1 for the address on the board,
		// 2026-12-08), so the address C0 gave is looked for from the end and
		// mask, gateway and DNS1 taken from the fields after it. Not found:
		// C0's address alone.
		if (r == Res::Ok) {
			char f[16];
			IpAddress a;
			for (int k = 4; k <= kSettingsFields; ++k) {
				if (!fieldFromEnd(_body, k, f, sizeof(f))) break;
				if (!IpAddress::parse(f, a) || !(a == _net.ip)) continue;
				if (fieldFromEnd(_body, k - 1, f, sizeof(f)) && IpAddress::parse(f, a)) _net.subnet = a;
				if (fieldFromEnd(_body, k - 2, f, sizeof(f)) && IpAddress::parse(f, a)) _net.gateway = a;
				if (fieldFromEnd(_body, k - 3, f, sizeof(f)) && IpAddress::parse(f, a)) _net.dns = a;
				if (_fromPage) pageSettings(k);
				break;
			}
		}
		_fromPage = false;
		_joining = false;
		_joinNow = false;
		_reportJoinFail = false;
		_linkUp = true;
		++_stJoins;
		_linkStep = 0;
		_nextLink = nowMs + _p.linkPollMs;
		if (_host) _host->addressChanged(_net);
		emitDev(DeviceEvent::LinkUp);
		break;
	}

	case Op::ApStart: {
		// A0: "[JOIN   ] SSID,ip,0,0" (ST's ActivateAP fails without it). AD:
		// OK (Zephyr's), the address Z6's unless a [JOIN] line says
		// otherwise. The mask isn't given: a /24 is assumed; the module is
		// the phones' gateway and DNS (its DHCP's; general knowledge, not
		// checked).
		IpAddress ip;
		if (r != Res::Ok) { joinFailed(nowMs); return; }
		if (_p.apStart == Param::ApStart::A0) {
			// The module's page joined a network (Inventek's manual: A0
			// answers only then, the access point shut): a station now. C?
			// next, for the mask, gateway, DNS and the passphrase.
			char ssid[33];
			if (pageJoin(_body, _bodyLen, ssid, sizeof(ssid), ip) && strcmp(ssid, _ssid) != 0) {
				memcpy(_ssid, ssid, strlen(ssid) + 1);
				memset(_pass, 0, sizeof(_pass));
				_apMode = false;
				_fromPage = true;
				_usedSinceReset = true;
				_net = NetConfig();
				_net.dhcp = true;
				_net.mac = _mac;
				_net.ip = ip;
				_joinStep = 5;   // nextJoin(): C?
				break;
			}
		}
		if (!joinAddress(_body, _bodyLen, ip)) {
			if (_p.apStart == Param::ApStart::A0) { joinFailed(nowMs); return; }
			ip = _p.apAddress;
		}
		_net = NetConfig();
		_net.dhcp = true;
		_net.mac = _mac;
		_net.ip = ip;
		_net.subnet = IpAddress(255, 255, 255, 0);
		_net.gateway = ip;
		_net.dns = ip;
		_joining = false;
		_joinNow = false;
		_reportJoinFail = false;
		_linkUp = true;
		_apUp = true;
		++_stJoins;
		if (_host) _host->addressChanged(_net);
		emitDev(DeviceEvent::LinkUp);
		break;
	}

	case Op::Leave:
		_leaveReq = false;
		loseLink(false);
		if (_wantJoin) { _joinNow = true; _nextJoin = nowMs; }
		break;

	case Op::LinkState:
		if (r != Res::Ok) { _linkStep = 0; _nextLink = nowMs + _p.linkPollMs; break; }
		if (_body[0] == '1') {
			_linkStep = 1;   // CR next
		} else {
			++_stLinkLosses;
			loseLink(true);
			if (_wantJoin) {
				_joinNow = true;
				_nextJoin = _p.rejoinMs ? nowMs + _p.rejoinMs : nowMs;
				if (!_p.rejoinMs) _joinNow = false;
			}
		}
		break;

	case Op::Rssi: {
		if (r == Res::Ok) {
			const char* p = _body;
			const bool neg = *p == '-';
			if (neg) ++p;
			uint32_t v;
			if (parseU(p, v) && v <= 128) _rssi = static_cast<int8_t>(neg ? -static_cast<int32_t>(v) : static_cast<int32_t>(v));
		}
		_linkStep = 0;
		_nextLink = nowMs + _p.linkPollMs;
		break;
	}

	case Op::Messages:
		// "[SOMA]...[EOMA]": a peer accepted (Zephyr's "[TCP SVR] Accepted
		// ip:port") makes every listening socket look at once.
		_nextMsg = nowMs + _p.msgPollMs;
		_lastMsg = nowMs;
		_msgSeen = true;
		_msgFresh = true;   // answered (ERROR too): the P? may follow
		if (r == Res::Ok) {
			_stAcceptsInMr.fetch_add(markAccepted(_body, _bodyLen, nowMs), std::memory_order_relaxed);
			_stApAssigned += countApDhcp(_body, _bodyLen);
		}
		break;

	case Op::Select:
		if (r == Res::Ok) _sel = si;
		else sockFail(static_cast<uint8_t>(si), nowMs);
		break;

	case Op::Stop:          // P6=0 / P5=0: refused when nothing was running, so not checked
		if (_cleanupSock >= 0 && si == _cleanupSock) cleanedUp(static_cast<uint8_t>(si));   // sent, superseded or not
		if (!sameReq) break;
		if (k->step == 0) k->leftoverClient = false;
		++k->step;
		if (k->req && k->want == Sock::Closed) {
			sockClosed(static_cast<uint8_t>(si));
		} else if (k->req) {   // a set-up's stop: nothing runs on this socket now
			k->mode = Sock::Closed;
			k->server = false;
			k->kept = false;
		}
		break;

	case Op::Release:       // P5=10: the served connection ended, the server listens on
		if (_p.releaseSettleMs) {   // answered either way: let the module settle
			_settling = true;
			_settleUntil = nowMs + _p.releaseSettleMs;
		}
		if (!sameReq) break;
		if (r == Res::Ok) {
			sockClosed(static_cast<uint8_t>(si));
			k->kept = true;
			k->keptPort = k->localPort;
		} else {
			k->mode = Sock::Listening;   // the server in an unknown state: the close goes on with P5=0
		}
		break;

	case Op::SetType: case Op::SetLocalPort: case Op::SetRemoteIp:
	case Op::SetRemotePort: case Op::SetBacklog:
		if (!sameReq) break;
		if (r != Res::Ok) { reqFailed(static_cast<uint8_t>(si)); break; }
		++k->step;
		break;

	case Op::Start: {
		const bool server = k->want == Sock::Listening;
		if (r != Res::Ok) {
			if (server && startRefused(static_cast<uint8_t>(si), nowMs)) return;
			// A refused server start: the module may run one the driver lost
			// track of on this socket or port; the next set-up stops it first.
			if (server) _leftoverServer = true;
			if (sameReq) reqFailed(static_cast<uint8_t>(si));
			break;
		}
		if (server) _alreadyRefused[si] = 0;
		// Running on the module even if superseded: a close that follows stops it.
		k->server = server;
		k->mode = server ? Sock::Listening : Sock::Established;
		k->acceptSeen = false;
		k->acceptWaiting = false;
		if (!sameReq) break;
		k->req = false;
		if (server) {
			k->nextPeer = nowMs + peerGap();
			emitSock(static_cast<uint8_t>(si), SocketEvent::Listening);
		} else {
			k->nextRx = nowMs;
			emitSock(static_cast<uint8_t>(si), SocketEvent::Connected);
		}
		break;
	}

	case Op::Peer: {
		if (k->mode != Sock::Listening || k->req) break;
		if (r != Res::Ok) { sockFail(static_cast<uint8_t>(si), nowMs); break; }
		// "0,0.0.0.0,..." while nobody is connected (ST's
		// WaitServerConnection). ST reads the peer's address from field 2
		// there, but its AT_ParseTransportSettings calls field 2 the local
		// address and field 4 the remote one: only "not 0.0.0.0" is relied on.
		const char* c = strchr(_body, ',');   // messages ahead of the fields were taken off in classify()
		char f[16] = {0};
		IpAddress ip;
		if (c) {
			const char* e = strchr(c + 1, ',');
			size_t len = e ? static_cast<size_t>(e - c - 1) : strlen(c + 1);
			if (len < sizeof(f)) { memcpy(f, c + 1, len); f[len] = 0; }
		}
		// The client's port: field 5 ("0,<peer>,<port>,<addr>,<client port>,...",
		// as the board answers; ST's parsers disagree on what fields 2 and 4
		// are). 0 if it isn't there.
		uint16_t peerPort = 0;
		{
			const char* p = _body;
			for (int n = 0; n < 4 && p; ++n) { p = strchr(p, ','); if (p) ++p; }
			if (p) {
				uint32_t v = 0;
				while (*p >= '0' && *p <= '9' && v <= 65535) v = v * 10 + static_cast<uint32_t>(*p++ - '0');
				if (v <= 65535) peerPort = static_cast<uint16_t>(v);
			}
		}
		if (IpAddress::parse(f, ip) && !ip.isZero()) {
			if (peerPort != 0 && claimedElsewhere(static_cast<uint8_t>(si), ip, peerPort, nowMs)) {
				++_stDoubleClaims;
				fault(nowMs, false, "answer (a peer on two sockets)");
				return;
			}
			k->acceptSeen = false;
			k->mode = Sock::Established;
			k->ip = ip;
			k->peerPort = peerPort;
			k->peerHeld = peerPort != 0;
			k->nextRx = nowMs;
			emitSock(static_cast<uint8_t>(si), SocketEvent::Connected);
		} else if (k->acceptSeen && k->acceptForPort) {
			// The module took a connection for this port and P? shows no peer:
			// it went before it was seen, and on the board (2026-12-08) the
			// server ended with it (no connection was taken after). Listen
			// again: P5=0 (this socket runs a server), set up, P5=1.
			k->acceptSeen = false;
			k->req = true;
			k->want = Sock::Listening;
			k->step = 0;
			++k->gen;
			_stRelistens.fetch_add(1, std::memory_order_relaxed);
		} else {
			// No peer, and either nothing was announced or the announcement
			// named a client's port (another server's, or one gone already).
			k->acceptSeen = false;
			k->nextPeer = nowMs + peerGap();
		}
		break;
	}

	case Op::SetReadLen:
		if (r != Res::Ok) { sockFail(static_cast<uint8_t>(si), nowMs); break; }
		k->r1 = _r1 = _pending;
		break;
	case Op::SetReadWait:
		if (r != Res::Ok) { sockFail(static_cast<uint8_t>(si), nowMs); break; }
		k->r2 = _r2 = _pending;
		break;
	case Op::SetSendWait:
		if (r != Res::Ok) { sockFail(static_cast<uint8_t>(si), nowMs); break; }
		k->s2 = _s2 = _pending;
		break;

	case Op::Read:
		if (k->mode != Sock::Established || k->req) break;   // closing: dropped
		if (r == Res::Ok) {
			if (_bodyLen) {
				if (_host) _host->rxDeliver(static_cast<uint8_t>(si), reinterpret_cast<const uint8_t*>(_body), _bodyLen);
				_stRx += _bodyLen;
				k->nextRx = nowMs;   // more may be waiting
			} else {
				k->nextRx = nowMs + _p.rxPollMs;
			}
		} else if (r == Res::Error) {
			sockFail(static_cast<uint8_t>(si), nowMs);   // the module says no: lost
		} else {
			// Neither OK nor ERROR: the peer closed (ST's "unexpected closed socket").
			k->req = true;
			k->want = Sock::Closed;
			k->step = 0;
			k->closeEv = SocketEvent::Closed;
			++k->gen;
		}
		break;

	case Op::Send:
		if (k->mode != Sock::Established) break;
		if (r == Res::Ok && !findBytes(_body, _bodyLen, "-1")) {
			_stTx += _sendLen;
		} else {
			sockFail(static_cast<uint8_t>(si), nowMs);
		}
		break;

	case Op::ScanAll:
		if (r == Res::Error) { scanDone(-1); break; }
		// Ok: every line. Other: cut at the buffer, so only lines that end.
		scanLines(r == Res::Ok);
		scanDone(_scanCount);
		break;

	case Op::ScanFirst:
	case Op::ScanNext:
		// A network an answer, MR for the next; OK ends it, ERROR fails it.
		// Every line of an answer is read: the board's module (2026-12-08)
		// put a lone line feed and "\r\n" before each network after the
		// first, in the same answer.
		if (r == Res::Error) { scanDone(-1); break; }
		if (r == Res::Ok) { scanLines(true); scanDone(_scanCount); break; }
		scanLines(true);
		if (++_scanSteps >= kScanMaxSteps) scanDone(_scanCount);   // a module that never says OK
		else _scanNext = true;
		break;

	case Op::Dns: {
		_dnsBusy = false;
		IpAddress ip;
		bool ok = false;
		if (r == Res::Ok) {
			char f[16];
			size_t len = strcspn(_body, "\r\n");
			if (len < sizeof(f)) {
				memcpy(f, _body, len);
				f[len] = 0;
				ok = IpAddress::parse(f, ip);
			}
		}
		if (!_dnsReq && _host) _host->resolved(ok, ip);   // a newer request replaces it
		break;
	}
	}
}

void Ism43362::joinFailed(uint32_t nowMs) {
	_joining = false;
	_joinStep = 0;
	if (_reportJoinFail) {
		_reportJoinFail = false;
		emitDev(DeviceEvent::JoinFailed);
	}
	if (_wantJoin && _p.rejoinMs) {
		_joinNow = true;
		_nextJoin = nowMs + _p.rejoinMs;
	} else {
		_joinNow = false;
	}
}

void Ism43362::loseLink(bool lost) {
	(void)lost;
	if (!_linkUp) return;
	_linkUp = false;
	_apUp = false;
	_rssi = 0;
	// The responder's server may still run on the module (no reset): stopped
	// before it starts again.
	if (_udp.st != Udp::Off || _udp.phase) udpOff(_ready, 0);
	if (_ready) {
		// No reset: what the module was running may still run (whether a lost
		// link or CD ends it isn't known). The next set-up stops it first.
		for (uint8_t i = 0; i < kSockets; ++i) {
			Sock& k = _s[i];
			if (k.kept || (k.mode != Sock::Closed && k.server)) _leftoverServer = true;
			if (k.mode != Sock::Closed && !k.server) k.leftoverClient = true;
		}
	}
	dropSockets(SocketEvent::Failed);
	NetConfig none;
	none.dhcp = true;
	none.mac = _mac;
	_net = none;
	if (_host) _host->addressChanged(none);
	emitDev(DeviceEvent::LinkDown);
}

// "[TCP SVR] Accepted ip:port" (MR's answer, or ahead of P?'s fields): the
// port is the listening one (the board's said ":80" for browsers). Those
// sockets look with P? at once; with no port read, every listening one.
// Returns how many it found.
uint32_t Ism43362::markAccepted(const char* text, size_t n, uint32_t nowMs) {
	const char* p = text;
	const char* end = text + n;
	uint32_t found = 0;
	while (p < end) {
		const char* a = static_cast<const char*>(findBytes(p, static_cast<size_t>(end - p), "Accepted"));
		if (a == nullptr) break;
		++found;
		p = a + 8;
		uint32_t port = 0;
		bool digits = false;
		const char* colon = nullptr;
		for (const char* q = p; q < end && *q != '[' && *q != '\r' && *q != '\n'; ++q)
			if (*q == ':') colon = q;
		if (colon != nullptr)
			for (const char* q = colon + 1; q < end && *q >= '0' && *q <= '9' && port <= 65535; ++q) {
				port = port * 10 + static_cast<uint32_t>(*q - '0');
				digits = true;
			}
		// The port is the server's on some firmware (":80", the board's on
		// 2026-12-08) and the client's on others (the same board with P8=6
		// and PK=1, 2026-12-16: "Accepted 192.168.1.216:61127"). One that is
		// none of our servers' ports says nothing about which: every server.
		if (digits) {
			bool ours = false;
			for (uint8_t i = 0; i < kSockets && !ours; ++i) {
				const Sock& k = _s[i];
				ours = ((k.server || k.mode == Sock::Listening) && k.localPort == port) || (k.kept && k.keptPort == port);
			}
			if (!ours) digits = false;
		}
		for (uint8_t i = 0; i < kSockets; ++i) {
			Sock& k = _s[i];
			// Its server busy with a connection (or kept by P5=10): another
			// may be waiting in the module; P? once it listens again.
			if (k.server && k.mode == Sock::Established && (!digits || k.localPort == port)) k.acceptWaiting = true;
			if (k.mode == Sock::Closed && k.kept && (!digits || k.keptPort == port)) k.acceptWaiting = true;
			if (k.mode != Sock::Listening || k.req) continue;
			if (digits && k.localPort != port) continue;
			k.acceptSeen = true;
			k.acceptForPort = digits;
			k.nextPeer = nowMs;
		}
	}
	return found;
}

bool Ism43362::anyListening() const {
	for (uint8_t i = 0; i < kSockets; ++i)
		if (!_s[i].req && _s[i].mode == Sock::Listening) return true;
	return false;
}

// P5=0 for a server the module may have kept went out on socket s. On the
// board P5=0 stopped every socket's server, so the others are failed too and
// listen again (their next start is plain: nothing is left over now).
void Ism43362::cleanedUp(uint8_t s) {
	_leftoverServer = false;
	_cleanupSock = -1;
	if (_p.responder && s != kUdpSock && _udp.st != Udp::Off) udpOff(false, 0);
	for (uint8_t i = 0; i < kSockets; ++i) {
		if (i == s) continue;
		Sock& k = _s[i];
		k.kept = false;
		if (k.mode == Sock::Closed || !k.server) continue;
		k.mode = Sock::Closed;
		k.server = false;
		if (k.req) {
			k.step = 0;   // a close or re-listen under way goes on from the start
			continue;
		}
		emitSock(i, SocketEvent::Failed);
	}
}

void Ism43362::clearLeftovers() {
	_leftoverServer = false;
	_cleanupSock = -1;
	for (uint8_t i = 0; i < kSockets; ++i) _s[i].leftoverClient = false;
}

// Everything on the module is gone (a reset, a lost network).
void Ism43362::dropSockets(SocketEvent ev) {
	for (uint8_t i = 0; i < kSockets; ++i) {
		Sock& k = _s[i];
		k.kept = false;
		if (k.req && k.want == Sock::Closed) {
			k.req = false;
			k.mode = Sock::Closed;
			emitSock(i, k.closeEv);
		} else if (k.req) {
			k.step = 0;   // a connect or listen not done: again once possible
			k.mode = Sock::Closed;
		} else if (k.mode != Sock::Closed) {
			k.mode = Sock::Closed;
			emitSock(i, ev);
		}
	}
}

// A connect or listen didn't go through.
void Ism43362::reqFailed(uint8_t s) {
	Sock& k = _s[s];
	k.req = false;
	// whatever the module half set up is stopped by the next request's own P6=0/P5=0
	if (k.mode != Sock::Closed) {
		k.req = true;
		k.want = Sock::Closed;
		k.step = 0;
		k.closeEv = SocketEvent::Failed;
		++k.gen;
		return;
	}
	emitSock(s, SocketEvent::Failed);
}

// A connection that broke: stop it on the module, then Failed.
void Ism43362::sockFail(uint8_t s, uint32_t nowMs) {
	(void)nowMs;
	Sock& k = _s[s];
	if (k.req && k.want == Sock::Closed) {   // already closing: finish it
		sockClosed(s);
		return;
	}
	if (k.req) {   // a connect/listen being set up
		reqFailed(s);
		return;
	}
	k.req = true;
	k.want = Sock::Closed;
	k.step = 0;
	k.closeEv = SocketEvent::Failed;
	++k.gen;
}

// Whether another socket holds this peer as its server's connection, or let
// it go less than Param::doubleClaimMs ago (see there).
bool Ism43362::claimedElsewhere(uint8_t s, const IpAddress& ip, uint16_t port, uint32_t nowMs) const {
	if (_p.doubleClaimMs == 0) return false;
	for (uint8_t i = 0; i < kSockets; ++i) {
		if (i == s) continue;
		const Sock& o = _s[i];
		if (!o.peerHeld || o.peerPort != port || !(o.ip == ip)) continue;
		if (o.mode == Sock::Established || nowMs - o.peerEnd < _p.doubleClaimMs) return true;
	}
	return false;
}

void Ism43362::sockClosed(uint8_t s) {
	Sock& k = _s[s];
	k.peerEnd = _nowMs;
	k.req = false;
	k.mode = Sock::Closed;
	k.server = false;
	k.acceptSeen = false;
	k.kept = false;
	emitSock(s, k.closeEv);
}

// --- what to do next -------------------------------------------------------------

bool Ism43362::select(uint8_t s, uint32_t nowMs) {
	if (_sel == static_cast<int8_t>(s)) return false;
	_txLen = 0;
	put("P0=");
	putU(s);
	put("\r");
	_opSock = static_cast<int8_t>(s);
	_opGen = _s[s].gen;
	return command(Op::Select, _p.cmdTimeoutMs, nowMs);
}

bool Ism43362::sockCmd(uint8_t s, Op op, uint32_t timeoutMs, uint32_t nowMs) {
	_opSock = static_cast<int8_t>(s);
	_opGen = _s[s].gen;
	return command(op, timeoutMs, nowMs);
}

bool Ism43362::nextSockReq(uint8_t s, uint32_t nowMs) {
	Sock& k = _s[s];
	if (k.want == Sock::Closed) {
		if (k.mode == Sock::Closed || !_ready) {   // nothing on the module
			// A server kept by P5=10 stays: xClient closes again after the
			// peer's close, and the next listen() takes the server back. A
			// listen() on another port or a connect() stops it.
			const bool kept = k.kept && _ready;
			sockClosed(s);
			k.kept = kept;
			return false;
		}
		if (select(s, nowMs)) return true;
		_txLen = 0;
		if (k.server && k.mode == Sock::Established && _p.keepListening) {
			put("P5=10\r");   // ST's CloseServerConnection: this client goes, the server stays
			return sockCmd(s, Op::Release, _p.cmdTimeoutMs, nowMs);
		}
		put(k.server ? "P5=0\r" : "P6=0\r");
		return sockCmd(s, Op::Stop, _p.cmdTimeoutMs, nowMs);
	}
	if (!_linkUp) return false;   // held until there's an address
	const bool server = k.want == Sock::Listening;
	if (server && k.kept && k.keptPort == k.localPort && k.step == 0) {
		// The module's server still listens on this socket (P5=10 left it):
		// nothing to send. Starting it again (P5=0, P5=1) is what stopped the
		// board's module taking connections.
		k.kept = false;
		k.server = true;
		k.mode = Sock::Listening;
		k.req = false;
		k.acceptSeen = false;
		// A client may be waiting already: P? at once if an "Accepted" came
		// while the last connection was served (or always, peerBackstopMs 0).
		k.nextPeer = k.acceptWaiting || !_p.peerBackstopMs ? nowMs : nowMs + peerGap();
		k.acceptWaiting = false;
		emitSock(s, SocketEvent::Listening);
		return false;
	}
	if (select(s, nowMs)) return true;
	_txLen = 0;
	// Zephyr's order: stop any client, any server, then set up; but only what
	// this socket is running. On the board (firmware C3.5.2.7, 2026-12-08)
	// P5=0 on a socket with no server answered "[TCP TSK] Killed" and stopped
	// the server another socket was running: a time client's set-up ended
	// the web server's listen.
	const bool hasClient = (k.mode != Sock::Closed && !k.server) || k.leftoverClient;
	const bool ownServer = (k.mode != Sock::Closed && k.server) || k.kept;   // a kept one on another port, or a connect
	const bool hasServer = ownServer || _leftoverServer;
	if (k.step == 0 && !hasClient) k.step = 1;
	if (k.step == 1 && !hasServer) k.step = 2;
	switch (k.step) {
	case 0: put("P6=0\r"); return sockCmd(s, Op::Stop, _p.cmdTimeoutMs, nowMs);
	case 1:
		if (_leftoverServer) {
			_cleanupSock = static_cast<int8_t>(s);
			++_stCleanups;
		}
		put("P5=0\r");
		return sockCmd(s, Op::Stop, _p.cmdTimeoutMs, nowMs);
	case 2: put("P1=0\r"); return sockCmd(s, Op::SetType, _p.cmdTimeoutMs, nowMs);   // TCP
	case 3: put("P2="); putU(k.localPort); put("\r"); return sockCmd(s, Op::SetLocalPort, _p.cmdTimeoutMs, nowMs);
	case 4:
		if (server) { put("P8="); putU(_p.backlog > 6 ? 6 : _p.backlog); put("\r"); return sockCmd(s, Op::SetBacklog, _p.cmdTimeoutMs, nowMs); }
		put("P3="); putIp(k.ip); put("\r");
		return sockCmd(s, Op::SetRemoteIp, _p.cmdTimeoutMs, nowMs);
	case 5:
		if (server) {
			if (_p.keepAliveMs) {
				put("PK=1,"); putU(_p.keepAliveMs); put("\r");
				return sockCmd(s, Op::SetBacklog, _p.cmdTimeoutMs, nowMs);   // a set-up step like P8
			}
			k.step = 6;
			put(_p.keepListening ? "P5=11\r" : "P5=1\r");
			return sockCmd(s, Op::Start, _p.cmdTimeoutMs, nowMs);
		}
		put("P4="); putU(k.port); put("\r");
		return sockCmd(s, Op::SetRemotePort, _p.cmdTimeoutMs, nowMs);
	case 6:
		if (server) { put(_p.keepListening ? "P5=11\r" : "P5=1\r"); return sockCmd(s, Op::Start, _p.cmdTimeoutMs, nowMs); }
		put("P6=1\r");
		return sockCmd(s, Op::Start, _p.connectTimeoutMs, nowMs);
	default:
		reqFailed(s);   // not reached
		return false;
	}
}

bool Ism43362::nextSend(uint8_t s, uint32_t nowMs) {
	if (select(s, nowMs)) return true;
	Sock& k = _s[s];
	const uint16_t wait = static_cast<uint16_t>(_p.sendTimeoutMs > 0xFFFE ? 0xFFFE : _p.sendTimeoutMs);
	if (k.s2 != wait || _s2 != wait) {
		_txLen = 0;
		put("S2="); putU(wait); put("\r");
		_pending = wait;
		return sockCmd(s, Op::SetSendWait, _p.cmdTimeoutMs, nowMs);
	}
	// "S3=nnnn\r" (ST's %04d, so 8 bytes: the data starts on a word) and
	// the data, one chip-select window.
	const size_t n = _host ? _host->txTake(s, _tx + 8, kTxChunk) : 0;
	if (n == 0) return false;
	_sendLen = static_cast<uint16_t>(n);
	memcpy(_tx, "S3=", 3);
	_tx[3] = static_cast<uint8_t>('0' + n / 1000 % 10);
	_tx[4] = static_cast<uint8_t>('0' + n / 100 % 10);
	_tx[5] = static_cast<uint8_t>('0' + n / 10 % 10);
	_tx[6] = static_cast<uint8_t>('0' + n % 10);
	_tx[7] = '\r';
	_txLen = static_cast<uint16_t>(8 + n);
	return sockCmd(s, Op::Send, _p.sendTimeoutMs + _p.cmdTimeoutMs, nowMs);
}

bool Ism43362::nextRead(uint8_t s, uint32_t nowMs) {
	const size_t room = _host ? _host->rxSpace(s) : 0;
	if (room == 0) return false;
	if (select(s, nowMs)) return true;
	Sock& k = _s[s];
	const uint16_t n = static_cast<uint16_t>(room < kRxChunk ? room : kRxChunk);
	if (k.r1 != n || _r1 != n) {
		_txLen = 0;
		put("R1="); putU(n); put("\r");
		_pending = n;
		return sockCmd(s, Op::SetReadLen, _p.cmdTimeoutMs, nowMs);
	}
	const uint16_t wait = static_cast<uint16_t>(_p.readWaitMs > 0xFFFE ? 0xFFFE : _p.readWaitMs);
	if (k.r2 != wait || _r2 != wait) {
		_txLen = 0;
		put("R2="); putU(wait); put("\r");
		_pending = wait;
		return sockCmd(s, Op::SetReadWait, _p.cmdTimeoutMs, nowMs);
	}
	_txLen = 0;
	put("R0\r");
	return sockCmd(s, Op::Read, _p.readWaitMs + _p.cmdTimeoutMs, nowMs);
}

bool Ism43362::nextPeer(uint8_t s, uint32_t nowMs) {
	if (select(s, nowMs)) return true;
	if (_p.msgBeforePeer && !_msgFresh) {   // ST's order: P0, MR, P?
		return text(Op::Messages, _p.cmdTimeoutMs, nowMs, "MR\r");
	}
	_txLen = 0;
	put("P?\r");
	_stPeerPolls.fetch_add(1, std::memory_order_relaxed);
	if (_s[s].acceptSeen) _stPeerOnAccept.fetch_add(1, std::memory_order_relaxed);
	return sockCmd(s, Op::Peer, _p.cmdTimeoutMs, nowMs);
}

bool Ism43362::nextJoin(uint32_t nowMs) {
	_txLen = 0;
	if (_apMode) {   // ST's ES_WIFI_ActivateAP: AS, A1, A2, AC, AT; then Z6, AD (Zephyr's) or A0 (ST's)
		switch (_joinStep) {
		case 0:
			put("AS=0,"); put(_ssid); put("\r");
			return command(Op::SetSsid, _p.cmdTimeoutMs, nowMs);
		case 1:
			put("A1="); putU(_pass[0] ? _p.apSecurity : 0); put("\r");
			return command(Op::SetSec, _p.cmdTimeoutMs, nowMs);
		case 2:
			if (_pass[0] == 0) { ++_joinStep; return nextJoin(nowMs); }   // open: none (Zephyr)
			put("A2="); put(_pass); put("\r");
			return command(Op::SetPass, _p.cmdTimeoutMs, nowMs);
		case 3:
			put("AC="); putU(_apChannel); put("\r");
			return command(Op::SetDhcp, _p.cmdTimeoutMs, nowMs);
		case 4:
			put("AT="); putU(_p.apMaxClients); put("\r");
			return command(Op::SetDhcp, _p.cmdTimeoutMs, nowMs);
		case 5:
			if (_p.apStart == Param::ApStart::A0) { ++_joinStep; return nextJoin(nowMs); }
			{
				char ip[16];
				put("Z6="); put(_p.apAddress.format(ip)); put("\r");
			}
			return command(Op::ApAddress, _p.cmdTimeoutMs, nowMs);
		default:
			put(_p.apStart == Param::ApStart::A0 ? "A0\r" : "AD\r");
			return command(Op::ApStart, _p.apStartTimeoutMs, nowMs);
		}
	}
	switch (_joinStep) {
	case 0:
		put("C1="); put(_ssid); put("\r");
		return command(Op::SetSsid, _p.cmdTimeoutMs, nowMs);
	case 1:
		if (_pass[0] == 0) { ++_joinStep; return nextJoin(nowMs); }
		put("C2="); put(_pass); put("\r");
		return command(Op::SetPass, _p.cmdTimeoutMs, nowMs);
	case 2:
		put("C3="); putU(_pass[0] ? _p.security : 0); put("\r");
		return command(Op::SetSec, _p.cmdTimeoutMs, nowMs);
	case 3:
		put("C4=1\r");   // DHCP (stm32duino's AT_NET_SET_DHCP)
		return command(Op::SetDhcp, _p.cmdTimeoutMs, nowMs);
	case 4:
		put("C0\r");
		return command(Op::Join, _p.joinTimeoutMs, nowMs);
	default:
		put("C?\r");
		return command(Op::Settings, _p.cmdTimeoutMs, nowMs);
	}
}

uint32_t Ism43362::idle(uint32_t nowMs) {
	// Start-up: I?, then Z5.
	if (!_ready) {
		if (_initStep == 0) {
			_txLen = 0;
			put("I?\r\n");   // ST's ES_WIFI_Init sends it so
			command(Op::Info, _p.cmdTimeoutMs, nowMs);
		} else {
			text(Op::Mac, _p.cmdTimeoutMs, nowMs, "Z5\r");
		}
		return 0;
	}

	// A scan holds the module from its first command to its last (each MR
	// is the next network, so nothing else may ask in between).
	if (_scanNext) {
		_scanNext = false;
		text(Op::ScanNext, _p.cmdTimeoutMs, nowMs, "MR\r");
		return 0;
	}

	if (_leaveReq) {
		_joining = false;
		_joinStep = 0;
		if (_apUp || _resetToJoin || (_apMode && _wantJoin && _usedSinceReset)) {
			if (_resetToJoin && !_apUp) ++_stJoinResets;
			_resetToJoin = false;
			// Out of the access point: a module reset (the only stop command
			// known is Zephyr's AE, unseen here). Ready again after it, then
			// the join wanted, if any. Into the access point from a module
			// that has joined or run sockets: a reset too (see
			// _usedSinceReset).
			_leaveReq = false;
			_staleJoin = false;
			loseLink(false);
			clearLeftovers();
			udpOff(false, nowMs);
			startReset(nowMs);
			return 0;
		}
		if (_linkUp || _staleJoin) {
			_staleJoin = false;
			text(Op::Leave, _p.cmdTimeoutMs, nowMs, "CD\r");
			return 0;
		}
		_leaveReq = false;
		if (!_wantJoin) emitDev(DeviceEvent::LinkDown);   // leave(): it ends so
		else { _joinNow = true; _nextJoin = nowMs; }      // join() elsewhere: on to it
	}

	if (!_linkUp && _wantJoin && (_joining || (_joinNow && due(nowMs, _nextJoin)))) {
		if (!_joining) { _joining = true; _joinStep = 0; }
		nextJoin(nowMs);
		return 0;
	}

	if (_scanReq) {   // a join under way returned above
		_scanReq = false;
		_scanBusy = true;
		if (scanEach()) text(Op::ScanFirst, _p.scanTimeoutMs, nowMs, "F0=2\r");
		else text(Op::ScanAll, _p.scanTimeoutMs, nowMs, "F0\r");
		return 0;
	}

	// Socket requests, then DNS, then data, round robin.
	for (uint8_t i = 0; i < kSockets; ++i) {
		const uint8_t s = static_cast<uint8_t>((_rr + i) % kSockets);
		if (_s[s].req && nextSockReq(s, nowMs)) return 0;
	}
	// The responder: its server set up, and a datagram's reply finished before
	// anything else (P4, P3 and S3 belong together).
	if (_p.responder && _linkUp) {
		if (_udp.phase && nextUdp(nowMs)) return 0;
		if (_udp.st != Udp::Running && due(nowMs, _udp.retryAt) && nextUdpSetup(nowMs)) return 0;
	}
	if (_dnsReq && _linkUp) {
		_dnsReq = false;
		_dnsBusy = true;
		_txLen = 0;
		put("D0="); put(_dnsName); put("\r");
		command(Op::Dns, _p.dnsTimeoutMs, nowMs);
		return 0;
	}
	for (uint8_t i = 0; i < kSockets; ++i) {
		const uint8_t s = static_cast<uint8_t>((_rr + i) % kSockets);
		Sock& k = _s[s];
		if (k.req || k.mode != Sock::Established) continue;
		// The turn passes on only after an R0 or S3: moving on after a P0,
		// R1, R2 or S2 would let two sockets undo each other's for ever.
		if ((_host && _host->txPending(s) && nextSend(s, nowMs)) || (due(nowMs, k.nextRx) && nextRead(s, nowMs))) {
			if (_op == Op::Read || _op == Op::Send) _rr = static_cast<uint8_t>(s + 1);
			return 0;
		}
	}
	if (_p.responder && _linkUp && _udp.st == Udp::Running && due(nowMs, _udp.nextRx) && nextUdp(nowMs)) return 0;
	for (uint8_t s = 0; s < kSockets; ++s) {
		Sock& k = _s[s];
		if (!k.req && k.mode == Sock::Listening && due(nowMs, k.nextPeer) && nextPeer(s, nowMs)) return 0;
	}
	// CS and CR are a station's; on the access point neither is sent.
	if (_linkUp && !_apUp && (_linkStep == 1 || due(nowMs, _nextLink))) {
		text(_linkStep == 1 ? Op::Rssi : Op::LinkState, _p.cmdTimeoutMs, nowMs, _linkStep == 1 ? "CR\r" : "CS\r");
		return 0;
	}
	// While a server listens, MR at the accept cadence: its "Accepted" is
	// what sends a P? (peerBackstopMs).
	const bool acceptMr = _p.peerBackstopMs && anyListening();
	const uint32_t msgAt = acceptMr && _msgSeen && static_cast<int32_t>(_lastMsg + _p.acceptPollMs - _nextMsg) < 0
	                     ? _lastMsg + _p.acceptPollMs : _nextMsg;
	if (due(nowMs, msgAt) || (acceptMr && !_msgSeen)) {
		text(Op::Messages, _p.cmdTimeoutMs, nowMs, "MR\r");
		return 0;
	}

	// Nothing now: how long until something is due.
	uint32_t wait = until(nowMs, msgAt);
	if (_linkUp && !_apUp) wait = wait < until(nowMs, _nextLink) ? wait : until(nowMs, _nextLink);
	if (_p.responder && _linkUp) {
		const uint32_t w = _udp.st == Udp::Running ? until(nowMs, _udp.nextRx) : until(nowMs, _udp.retryAt);
		if (w < wait) wait = w;
	}
	if (!_linkUp && _wantJoin && _joinNow) {
		const uint32_t w = until(nowMs, _nextJoin);
		if (w < wait) wait = w;
	}
	for (uint8_t s = 0; s < kSockets; ++s) {
		const Sock& k = _s[s];
		uint32_t w = 0xFFFFFFFF;
		if (k.mode == Sock::Established && !k.req) w = until(nowMs, k.nextRx);
		else if (k.mode == Sock::Listening && !k.req) w = until(nowMs, k.nextPeer);
		if (w < wait) wait = w;
	}
	if (wait == 0) wait = 1;   // due but held back (no room yet): not a spin
	return wait;
}

// --- the UDP responder (socket kUdpSock) ------------------------------------------

void Ism43362::udpOff(bool stopFirst, uint32_t retryAt) {
	if (_udp.phase) ++_stUdpDropped;   // a datagram half answered
	_udp.st = Udp::Off;
	_udp.step = 0;
	_udp.phase = 0;
	_udp.stopFirst = _udp.stopFirst || stopFirst;
	_udp.retryAt = retryAt;
}

// P0, [P5=0], P1=1, P2=port, P5=1: Zephyr's UDP server.
bool Ism43362::nextUdpSetup(uint32_t nowMs) {
	if (select(kUdpSock, nowMs)) return true;
	_udp.st = Udp::Setup;
	if (_udp.step == 0 && !_udp.stopFirst) _udp.step = 1;
	_txLen = 0;
	switch (_udp.step) {
	case 0: put("P5=0\r"); break;
	case 1: put("P1=1\r"); break;   // UDP (ST's ES_WIFI_UDP_CONNECTION)
	case 2: put("P2="); putU(_p.responderPort); put("\r"); break;
	default: put("P5=1\r"); break;
	}
	return sockCmd(kUdpSock, Op::UdpSetup, _p.cmdTimeoutMs, nowMs);
}

bool Ism43362::nextUdp(uint32_t nowMs) {
	if (select(kUdpSock, nowMs)) return true;
	Sock& k = _s[kUdpSock];
	_txLen = 0;
	switch (_udp.phase) {
	case 0: {
		// R1 as the TCP sockets ask (their value stays, so neither sends it
		// again); a datagram over kUdpBuf is dropped.
		const uint16_t n = kRxChunk;
		if (k.r1 != n || _r1 != n) {
			put("R1="); putU(n); put("\r");
			_pending = n;
			return sockCmd(kUdpSock, Op::SetReadLen, _p.cmdTimeoutMs, nowMs);
		}
		const uint16_t wait = static_cast<uint16_t>(_p.readWaitMs > 0xFFFE ? 0xFFFE : _p.readWaitMs);
		if (k.r2 != wait || _r2 != wait) {
			put("R2="); putU(wait); put("\r");
			_pending = wait;
			return sockCmd(kUdpSock, Op::SetReadWait, _p.cmdTimeoutMs, nowMs);
		}
		put("R0\r");
		return sockCmd(kUdpSock, Op::UdpRead, _p.readWaitMs + _p.cmdTimeoutMs, nowMs);
	}
	case 1:
		if (_p.msgBeforePeer && !_msgFresh) return text(Op::Messages, _p.cmdTimeoutMs, nowMs, "MR\r");
		put("P?\r");
		return sockCmd(kUdpSock, Op::UdpPeer, _p.cmdTimeoutMs, nowMs);
	case 2:
		put("P4="); putU(_udp.fromPort); put("\r");
		return sockCmd(kUdpSock, Op::UdpSetPort, _p.cmdTimeoutMs, nowMs);
	case 3:
		put("P3="); putIp(_udp.from); put("\r");
		return sockCmd(kUdpSock, Op::UdpSetIp, _p.cmdTimeoutMs, nowMs);
	default: {
		const uint16_t wait = static_cast<uint16_t>(_p.sendTimeoutMs > 0xFFFE ? 0xFFFE : _p.sendTimeoutMs);
		if (k.s2 != wait || _s2 != wait) {
			put("S2="); putU(wait); put("\r");
			_pending = wait;
			return sockCmd(kUdpSock, Op::SetSendWait, _p.cmdTimeoutMs, nowMs);
		}
		const uint16_t n = _udp.len;
		memcpy(_tx, "S3=", 3);
		_tx[3] = static_cast<uint8_t>('0' + n / 1000 % 10);
		_tx[4] = static_cast<uint8_t>('0' + n / 100 % 10);
		_tx[5] = static_cast<uint8_t>('0' + n / 10 % 10);
		_tx[6] = static_cast<uint8_t>('0' + n % 10);
		_tx[7] = '\r';
		memcpy(_tx + 8, _udpBuf, n);
		_txLen = static_cast<uint16_t>(8 + n);
		return sockCmd(kUdpSock, Op::UdpSend, _p.sendTimeoutMs + _p.cmdTimeoutMs, nowMs);
	}
	}
}

void Ism43362::finishUdp(Op op, Res r, uint32_t nowMs) {
	const uint32_t retry = nowMs + _p.responderRetryMs;
	Sock& k = _s[kUdpSock];
	switch (op) {
	case Op::Select:
		if (r == Res::Ok) { _sel = static_cast<int8_t>(kUdpSock); break; }
		if (_udp.st == Udp::Running) {   // a datagram's commands: given up, read again later
			if (_udp.phase) ++_stUdpDropped;
			_udp.phase = 0;
			_udp.nextRx = retry;
		} else {
			udpOff(false, retry);
		}
		break;
	case Op::UdpSetup:
		if (_udp.step == 0) {
			// P5=0, answered or not. On the board P5=0 stopped every socket's
			// server: the TCP servers are failed and listen again.
			_udp.stopFirst = false;
			cleanedUp(kUdpSock);
			_udp.step = 1;
			break;
		}
		if (r != Res::Ok) {
			if (_udp.step == 3 && startRefused(kUdpSock, nowMs)) return;
			// P5=1 refused: a server may already run there (a link lost without
			// a reset): stopped first next time.
			udpOff(_udp.step == 3, retry);
			break;
		}
		if (++_udp.step > 3) {
			_alreadyRefused[kUdpSock] = 0;
			_udp.st = Udp::Running;
			_udp.step = 0;
			udpNext(nowMs);
			++_stUdpStarts;
		}
		break;
	case Op::SetReadLen:
	case Op::SetReadWait:
	case Op::SetSendWait:
		if (r != Res::Ok) {
			if (op == Op::SetSendWait) { ++_stUdpDropped; udpNext(nowMs); }
			else udpOff(true, retry);
			break;
		}
		if (op == Op::SetReadLen) k.r1 = _r1 = _pending;
		else if (op == Op::SetReadWait) k.r2 = _r2 = _pending;
		else k.s2 = _s2 = _pending;
		break;
	case Op::UdpRead:
		if (r == Res::Error) { udpOff(true, retry); break; }   // the server is gone: set up again
		if (r == Res::Ok && _bodyLen > 0) {
			++_stUdpIn;
			if (_bodyLen > kUdpBuf) { ++_stUdpDropped; udpNext(nowMs); break; }
			memcpy(_udpBuf, _body, _bodyLen);
			_udp.len = _bodyLen;
			_udp.phase = 1;
			break;
		}
		_udp.nextRx = nowMs + _p.rxPollMs;   // nothing (an answer without OK too)
		break;
	case Op::UdpPeer: {
		// The sender, as ST's ES_WIFI_ReceiveDataFrom reads it: the port from
		// field 4 (0-based); the address from field 3 there, but field 1 is
		// what ST's WaitServerConnection takes as a peer's, so whichever of the
		// two isn't the module's own address (field 3 first).
		bool ok = false;
		if (r == Res::Ok) {
			char f[16];
			uint32_t port = 0;
			IpAddress a;
			if (fieldAt(_body, 4, f, sizeof f) && parseU(f, port) && port > 0 && port <= 65535) {
				for (int idx : {3, 1}) {
					if (fieldAt(_body, idx, f, sizeof f) && IpAddress::parse(f, a) && !a.isZero() && !(a == _net.ip)) {
						_udp.from = a;
						_udp.fromPort = static_cast<uint16_t>(port);
						ok = true;
						break;
					}
				}
			}
		}
		if (!ok) { ++_stUdpDropped; udpNext(nowMs); break; }
		const size_t n = _p.responder->respond(_udp.from, _udp.fromPort, _udpBuf, _udp.len, kUdpBuf, nowMs);
		if (n == 0 || n > kUdpBuf) { udpNext(nowMs); break; }   // nothing to send
		_udp.len = static_cast<uint16_t>(n);
		_udp.phase = 2;
		break;
	}
	case Op::UdpSetPort:
	case Op::UdpSetIp:
		if (r != Res::Ok) { ++_stUdpDropped; udpNext(nowMs); break; }
		++_udp.phase;
		break;
	case Op::UdpSend:
		if (r == Res::Ok && !findBytes(_body, _bodyLen, "-1")) ++_stUdpOut;
		else ++_stUdpDropped;
		udpNext(nowMs);
		break;
	default:
		break;
	}
}

bool Ism43362::parseMac(const char* s, MacAddress& m) {
	// "C4:7F:51:01:02:03" (Zephyr reads it as hex pairs split by ':')
	for (int i = 0; i < 6; ++i) {
		unsigned v = 0;
		int d = 0;
		for (; d < 2; ++d) {
			const char c = *s;
			unsigned x;
			if (c >= '0' && c <= '9') x = static_cast<unsigned>(c - '0');
			else if (c >= 'A' && c <= 'F') x = static_cast<unsigned>(c - 'A' + 10);
			else if (c >= 'a' && c <= 'f') x = static_cast<unsigned>(c - 'a' + 10);
			else break;
			v = v * 16 + x;
			++s;
		}
		if (d == 0) return false;
		m.b[i] = static_cast<uint8_t>(v);
		if (i < 5) {
			if (*s != ':') return false;
			++s;
		}
	}
	return true;
}

} // namespace eswifi
