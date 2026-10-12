// Host test for Pstm.h, and for teseo<TTransport> and xteseo against a
// simulated Teseo module on a simulated UART.
//
// g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -I../inc -I../../nmea/inc -I../../inc -Istub -I../../../iTransport/itransport/inc teseo_test.cpp -o teseo_test
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <deque>
#include <string>
#include <vector>
#include "xteseo.h"   // pulls in teseo.h

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static std::string sentence(const std::string& body) {
	uint8_t x = 0;
	for (char c : body) x ^= (uint8_t)c;
	char tail[8];
	snprintf(tail, sizeof tail, "*%02X\r\n", x);
	return "$" + body + tail;
}

// ---- the simulated module ----
//
// Teseo III as ST's X-CUBE-GNSS1 talks to it: commands with or without
// a checksum, $PSTM answers with one. The message list (CDB-IDs 201 and
// 228) is in RAM and in flash; $PSTMCFGMSGL changes RAM, $PSTMSAVEPAR
// copies RAM to flash, $PSTMSRR reboots from flash (silent for
// bootMs). Every second it sends the sentences its list switches on, at
// bytesPerMs (12 is 115200 baud).
struct Module {
	enum Format { Hex0x, PlainHex, Decimal } format = Hex0x;   // how $PSTMSETPAR shows a value
	bool     hearsUs = true;
	bool     silent = false;
	bool     fix = true;
	bool     refuseList = false;   // $PSTMCFGMSGLERROR
	bool     refuseSave = false;   // $PSTMSAVEPARERROR
	bool     saveForgets = false;  // answers OK but flash keeps the old list
	bool     neverBoots = false;   // after $PSTMSRR it stays silent (set it after the first start)
	int      dropAnswers = 0;
	unsigned bytesPerMs = 12;
	uint32_t bootMs = 300;

	uint32_t flashLow = 0x18004F, flashHigh = 0;   // ST's GetPos default list
	uint32_t ramLow = 0, ramHigh = 0;

	// What happened.
	int writes = 0, badLines = 0, saves = 0, resets = 0, lists = 0, reads = 0, gllSent = 0;
	std::vector<std::string> commands;   // bodies, without $ and *hh
	int withChecksum = 0;

	iTransportRxSink* sink = nullptr;
	std::deque<uint8_t> out;
	const uint8_t* pending = nullptr;
	size_t   pendingLen = 0;
	bool     started = false;
	uint32_t now = 0, lastOut = 0;
	uint32_t bootUntil = 0;
	bool     booting = false;
	std::string line;

	void say(const std::string& s) { out.insert(out.end(), s.begin(), s.end()); }

	void boot() {
		ramLow = flashLow;
		ramHigh = flashHigh;
		out.clear();
		line.clear();
		booting = true;
		bootUntil = now + bootMs;
	}

	bool write(const uint8_t* d, size_t n) {
		if (pending) return false;
		++writes;
		pending = d; pendingLen = n;
		return true;
	}

	std::string value(uint32_t v) const {
		char b[16];
		if (format == Hex0x) snprintf(b, sizeof b, "0x%08x", (unsigned)v);
		else if (format == PlainHex) snprintf(b, sizeof b, "%x", (unsigned)v);
		else snprintf(b, sizeof b, "%u", (unsigned)v);
		return b;
	}

	void answer(const std::string& body) {
		if (dropAnswers > 0) { --dropAnswers; return; }
		say(sentence(body));
	}

	void handleLine(const std::string& l) {   // "$..." with or without "*hh"
		if (l.size() < 2 || l[0] != '$') { ++badLines; return; }
		std::string body = l.substr(1);
		const size_t star = body.find('*');
		if (star != std::string::npos) {
			if (star + 3 != body.size()) { ++badLines; return; }
			uint8_t x = 0;
			for (size_t i = 0; i < star; ++i) x ^= (uint8_t)body[i];
			if (strtoul(body.substr(star + 1).c_str(), nullptr, 16) != x) { ++badLines; return; }
			body = body.substr(0, star);
			++withChecksum;
		}
		commands.push_back(body);
		std::vector<std::string> f;
		size_t p = 0;
		for (;;) { const size_t c = body.find(',', p); f.push_back(body.substr(p, c - p)); if (c == std::string::npos) break; p = c + 1; }
		if (f[0] == "PSTMGETSWVER") {
			answer("PSTMVER,GNSSLIB_8.4.18.25_ARM");
		} else if (f[0] == "PSTMGETPAR" && f.size() == 2) {
			++reads;
			if (f[1] == "1201") answer("PSTMSETPAR,1201," + value(ramLow));
			else if (f[1] == "1228") answer("PSTMSETPAR,1228," + value(ramHigh));
		} else if (f[0] == "PSTMCFGMSGL" && f.size() == 5) {
			++lists;
			if (refuseList || f[1] != "0" || f[2] != "1") { answer("PSTMCFGMSGLERROR"); return; }
			ramLow = (uint32_t)strtoul(f[3].c_str(), nullptr, 16);
			ramHigh = (uint32_t)strtoul(f[4].c_str(), nullptr, 16);
			answer("PSTMCFGMSGLOK");
		} else if (f[0] == "PSTMSAVEPAR") {
			++saves;
			if (refuseSave) { answer("PSTMSAVEPARERROR"); return; }
			if (!saveForgets) { flashLow = ramLow; flashHigh = ramHigh; }
			answer("PSTMSAVEPAROK");
		} else if (f[0] == "PSTMSRR") {
			++resets;
			boot();
		}
	}

	void receive(const uint8_t* d, size_t n) {
		if (!hearsUs || booting) return;
		for (size_t i = 0; i < n; ++i) {
			const char c = (char)d[i];
			if (c == '\r') continue;
			if (c == '\n') { handleLine(line); line.clear(); } else line += c;
		}
	}

	bool on(uint32_t bit) const { return (ramLow & bit) != 0; }

	void output() {
		const uint32_t s = now / 1000;
		char t[16];
		snprintf(t, sizeof t, "%02u%02u%02u.000", (unsigned)(s / 3600 % 24), (unsigned)(s / 60 % 60), (unsigned)(s % 60));
		const std::string T = t;
		if (on(pstm::kMsgGGA)) say(sentence(fix ? "GNGGA," + T + ",4042.6142,N,07400.4168,W,1,12,0.80,39.2,M,-34.2,M,,"
		                                       : "GNGGA," + T + ",,,,,0,00,,,M,,M,,"));
		if (on(pstm::kMsgGSA)) say(sentence(fix ? "GNGSA,A,3,10,32,27,14,18,22,,,,,,,1.32,0.80,0.83" : "GNGSA,A,1,,,,,,,,,,,,,,,"));
		if (on(pstm::kMsgRMC)) say(sentence(fix ? "GNRMC," + T + ",A,4042.6142,N,07400.4168,W,0.08,215.20,121026,,,A"
		                                       : "GNRMC," + T + ",V,,,,,0.00,0.00,121026,,,N"));
		if (on(pstm::kMsgGSV)) say(sentence("GPGSV,1,1,03,10,63,137,17,32,61,050,,27,45,207,32"));
		if (on(pstm::kMsgGLL)) { ++gllSent; say(sentence(fix ? "GNGLL,4042.6142,N,07400.4168,W," + T + ",A,A"
		                                                      : "GNGLL,,,,," + T + ",V,N")); }
		if (on(pstm::kMsgGNS) && fix) say(sentence("GNGNS," + T + ",4042.6142,N,07400.4168,W,AA,12,0.8,39.2,-34.2,,"));
	}

	void tick(uint32_t t) {
		now = t;
		if (!started) { started = true; lastOut = t; boot(); bootUntil = t; }
		if (booting && (int32_t)(t - bootUntil) >= 0 && !neverBoots) booting = false;
		if (pending) { receive(pending, pendingLen); pending = nullptr; }
		if ((uint32_t)(t - lastOut) >= 1000) {
			lastOut += 1000;
			if (!silent && !booting) output();
		}
		for (unsigned i = 0; i < bytesPerMs && !out.empty(); ++i) {
			const uint8_t b = out.front();
			out.pop_front();
			if (sink) sink->onByteReceived(b);
		}
	}
};

class SimUart : public iTransport {
public:
	explicit SimUart(Module* m) : _m(m) {}
	bool write(const uint8_t* d, size_t n) override { return _m->write(d, n); }
	void setRxSink(iTransportRxSink& s) override { _m->sink = &s; }
private:
	Module* _m;
};

typedef teseo<SimUart> Gps;

template <typename G>
static void run(G& gps, Module& m, uint32_t& t, uint32_t ms, uint32_t every = 1) {
	for (uint32_t i = 0; i < ms; ++i, ++t) {
		m.tick(t);
		if (i % every == 0) gps.main(t);
	}
}

static const int32_t kLat = 407102367, kLon = -740069467;   // 40 42.6142 N, 74 00.4168 W

template <typename G>
static bool positionIs(G& g) {
	int32_t a = 0, b = 0;
	return g.position(&a, &b) && a == kLat && b == kLon;
}

static const uint32_t kWanted = pstm::kMsgGGA | pstm::kMsgGSA | pstm::kMsgRMC | pstm::kMsgGSV;   // the default

static int count(const Module& m, const std::string& prefix) {
	int n = 0;
	for (const std::string& c : m.commands) if (c.compare(0, prefix.size(), prefix) == 0) ++n;
	return n;
}

// ---- $PSTM builders, against ST's X-CUBE-GNSS1 formats ----

static void testBuilders() {
	char b[80];
	pstm::getSwVersion(b, sizeof b);             CHECK(std::string(b) == "$PSTMGETSWVER\r\n");
	pstm::getPar(b, sizeof b, 1201);             CHECK(std::string(b) == "$PSTMGETPAR,1201\r\n");
	pstm::savePar(b, sizeof b);                  CHECK(std::string(b) == "$PSTMSAVEPAR\r\n");
	pstm::systemReset(b, sizeof b);              CHECK(std::string(b) == "$PSTMSRR\r\n");
	// ST: snprintf("$PSTMCFGMSGL,%d,%d,%x,%x", 0, 1, lowMask, highMask)
	pstm::cfgMsgList(b, sizeof b, 0, 1, 0x18004F, 0);
	CHECK(std::string(b) == "$PSTMCFGMSGL,0,1,18004f,0\r\n");
	pstm::cfgMsgList(b, sizeof b, 0, 1, 0x80046, 1u << 18);
	CHECK(std::string(b) == "$PSTMCFGMSGL,0,1,80046,40000\r\n");
	CHECK(kWanted == 0x80046);
	// With a checksum: XOR of "PSTMSAVEPAR" is 0x58
	pstm::savePar(b, sizeof b, true);            CHECK(std::string(b) == "$PSTMSAVEPAR*58\r\n");
	CHECK(pstm::getPar(b, 10, 1201) == 0);       // too small: nothing, not a cut-off command

	CHECK(pstm::valueIs("0x0018004f", 10, 0x18004F) && pstm::valueIs("18004F", 6, 0x18004F));
	CHECK(pstm::valueIs("1572943", 7, 0x18004F));                 // decimal
	CHECK(!pstm::valueIs("0x0018004e", 10, 0x18004F) && !pstm::valueIs("", 0, 0));
	CHECK(pstm::valueIs("0", 1, 0) && pstm::valueIs("0x0", 3, 0));
	CHECK(!pstm::valueIs("0x1572943", 9, 1572943));              // 0x: hex only
	CHECK(!pstm::valueIs("1Z", 2, 1) && !pstm::valueIs("4294967296", 10, 0));   // past 32 bits
}

// ---- the driver ----

static void testListenOnly() {
	Module m;
	Gps gps(teseo_param_t(false), &m);
	uint32_t t = 0;
	GnssData d;
	run(gps, m, t, 10);
	CHECK(!gps.getData(&d));
	run(gps, m, t, 1500);
	CHECK(m.writes == 0 && gps.configStatus() == teseo_config_status_t::NotDone);
	CHECK(gps.newData() && gps.getData(&d) && positionIs(gps));
	CHECK(d.fixType == 3 && d.satellitesUsed == 12 && fabsf(d.altitudeM - 39.2f) < 1e-3f);
	CHECK(gps.nmeaStats().checksumErrors == 0 && gps.nmeaStats().malformed == 0);
}

static void testAlreadyConfigured(Module::Format f) {
	Module m;
	m.format = f;
	m.flashLow = kWanted;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 1500);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(std::string(gps.version()) == "GNSSLIB_8.4.18.25_ARM");
	CHECK(m.lists == 0 && m.saves == 0 && m.resets == 0 && m.reads == 2);   // nothing written
	CHECK(gps.stats().saves == 0 && m.badLines == 0 && m.withChecksum == 0);
	run(gps, m, t, 1500);
	CHECK(positionIs(gps));
}

static void testWritesAndVerifies() {
	Module m;   // flash holds ST's default 0x18004F: GLL and GNS too
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 3000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(m.flashLow == kWanted && m.flashHigh == 0 && m.ramLow == kWanted);
	CHECK(m.lists == 1 && m.saves == 1 && m.resets == 1 && m.reads == 4);   // read, write, save, reset, read back
	CHECK(gps.stats().saves == 1);
	CHECK(count(m, "PSTMCFGMSGL,0,1,80046,0") == 1);
	// GLL and GNS are no longer sent
	const int gll = m.gllSent;
	run(gps, m, t, 3000);
	CHECK(positionIs(gps));
	CHECK(m.gllSent == gll);
	// A later start finds it done: no second write to the module's flash
	Module& same = m;
	Gps again(teseo_param_t(true), &same);
	run(again, same, t, 2000);
	CHECK(again.configStatus() == teseo_config_status_t::Done && same.saves == 1);
}

static void testHighWord() {
	Module m;
	m.flashLow = kWanted;
	teseo_param_t p(true);
	p.messagesHigh = 1u << (50 - 32);   // ST's odometer messages
	Gps gps(p, &m);
	uint32_t t = 0;
	run(gps, m, t, 3000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(m.flashHigh == (1u << 18) && m.saves == 1);
}

static void testWithChecksum() {
	Module m;
	teseo_param_t p(true);
	p.checksum = true;
	Gps gps(p, &m);
	uint32_t t = 0;
	run(gps, m, t, 3000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(m.withChecksum == (int)m.commands.size() && m.badLines == 0);
}

static void testListRefused() {
	Module m;
	m.refuseList = true;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 2000);
	CHECK(gps.configStatus() == teseo_config_status_t::Rejected);
	CHECK(gps.configStep() == teseo_step_t::WriteList);
	CHECK(m.saves == 0 && m.resets == 0);
	CHECK(positionIs(gps));   // still running on what it sends
}

static void testSaveRefused() {
	Module m;
	m.refuseSave = true;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 2000);
	CHECK(gps.configStatus() == teseo_config_status_t::Rejected && gps.configStep() == teseo_step_t::Save);
	CHECK(m.resets == 0);
}

// The save says OK but nothing sticks: Unverified, and only one save.
static void testSaveForgets() {
	Module m;
	m.saveForgets = true;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 6000);
	CHECK(gps.configStatus() == teseo_config_status_t::Unverified);
	CHECK(gps.configStep() == teseo_step_t::VerifyHigh || gps.configStep() == teseo_step_t::VerifyLow);
	CHECK(m.saves == 1 && m.resets == 1 && gps.stats().saves == 1);
	CHECK(positionIs(gps));
}

static void testNoAnswer() {
	Module m;
	m.hearsUs = false;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 2900);
	CHECK(gps.configStatus() == teseo_config_status_t::NotDone);
	run(gps, m, t, 300);
	CHECK(gps.configStatus() == teseo_config_status_t::NoAnswer && gps.configStep() == teseo_step_t::Version);
	CHECK(m.writes == 3 && gps.stats().cfgResends == 2);
	CHECK(positionIs(gps));
	// Its RX wired up later: the next retry finds it
	m.hearsUs = true;
	run(gps, m, t, 31000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done && m.saves == 1);
	CHECK(m.writes > 3);
}

static void testLostAnswer() {
	Module m;
	m.flashLow = kWanted;
	m.dropAnswers = 1;   // the version reply
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 3000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(gps.stats().cfgResends == 1 && count(m, "PSTMGETSWVER") == 2);
}

// It never comes back after $PSTMSRR: NoAnswer after the boot wait, then
// silence makes it a failure, and it starts again.
static void testNeverBoots() {
	Module m;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	run(gps, m, t, 10);
	m.neverBoots = true;
	run(gps, m, t, 2990);
	CHECK(m.resets == 1);
	CHECK(gps.state() == teseo_boot_wait_state);
	run(gps, m, t, 7500);   // just past 10 s after the reset
	CHECK(gps.configStatus() == teseo_config_status_t::NoAnswer && gps.configStep() == teseo_step_t::Reset);
	run(gps, m, t, 3000);
	GnssData d;
	CHECK(!gps.getData(&d) && !positionIs(gps));
	CHECK(m.resets == 1 && m.saves == 1);   // it keeps trying to talk, but never saves or resets again
	// It comes back (power cycle): configured again, now from flash
	m.neverBoots = false;
	m.boot();
	run(gps, m, t, 2000);
	CHECK(positionIs(gps));
	run(gps, m, t, 32000);   // set up again within teseo_noanswer_retry_ms, if it had given up
	CHECK(gps.configStatus() == teseo_config_status_t::Done && positionIs(gps));
	CHECK(m.saves == 1);     // found in flash: no second save
}

static void testSilenceAndRecovery() {
	Module m;
	m.flashLow = kWanted;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	GnssData d;
	run(gps, m, t, 3000);
	CHECK(positionIs(gps));
	m.silent = true;   // no NMEA, though it still answers commands
	run(gps, m, t, 2900);
	CHECK(gps.state() == teseo_error_state);
	CHECK(!gps.getData(&d) && !d.positionValid);
	m.silent = false;
	run(gps, m, t, 4000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done && positionIs(gps));
	CHECK(gps.state() == teseo_listening_state && m.saves == 0);
}

static void testNoFix() {
	Module m;
	m.fix = false;
	Gps gps(teseo_param_t(false), &m);
	uint32_t t = 0;
	GnssData d;
	run(gps, m, t, 1500);
	CHECK(gps.getData(&d) && !d.positionValid);
	int32_t a, b;
	CHECK(!gps.position(&a, &b));
	m.fix = true;
	run(gps, m, t, 1100);
	CHECK(positionIs(gps));
}

// main() called every 120 ms at 115200 baud: the 1 KB ring overflows only
// if a second's output passes 1 KB, which it doesn't here
static void testSlowCaller() {
	Module m;
	Gps gps(teseo_param_t(false), &m);
	uint32_t t = 0;
	run(gps, m, t, 5000, 80);
	CHECK(gps.stats().rxOverflows == 0 && positionIs(gps));
}

static void testTickRollover() {
	Module m;
	Gps gps(teseo_param_t(true), &m);
	uint32_t t = 0xFFFFF000u;
	run(gps, m, t, 10000);
	CHECK(gps.configStatus() == teseo_config_status_t::Done);
	CHECK(positionIs(gps) && gps.state() == teseo_listening_state);
}

static void testRtosVariant() {
	Module m;
	g_rtos = SimRtos();
	int threadToken = 0;
	g_rtos.current = &threadToken;
	xteseo<SimUart> gps(teseo_param_t(true), &m);
	uint32_t t = 0;
	for (uint32_t i = 0; i < 4000; ++i, ++t) { m.tick(t); gps.main(t); }
	CHECK(g_rtos.sets > 0 && g_rtos.blocks > 0);
	CHECK(g_rtos.lastTimeout <= teseo_max_sleep_ms);
	CHECK(gps.configStatus() == teseo_config_status_t::Done && positionIs(gps));
}

int main() {
	testBuilders();
	testListenOnly();
	testAlreadyConfigured(Module::Hex0x);
	testAlreadyConfigured(Module::PlainHex);
	testAlreadyConfigured(Module::Decimal);
	testWritesAndVerifies();
	testHighWord();
	testWithChecksum();
	testListRefused();
	testSaveRefused();
	testSaveForgets();
	testNoAnswer();
	testLostAnswer();
	testNeverBoots();
	testSilenceAndRecovery();
	testNoFix();
	testSlowCaller();
	testTickRollover();
	testRtosVariant();
	printf("teseo_test: %d checks, %d failures\n", g_checks, g_failures);
	return g_failures ? 1 : 0;
}
