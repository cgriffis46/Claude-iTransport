/*
 * Ism43362_test.cpp
 *
 * Host test for eswifi::Ism43362, the state machine on its own: one thread,
 * a simulated clock, a simulated module (test/sim/SimIsm43362.h) and a
 * plain host standing in for xWifi. No hardware, HAL or RTOS.
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -I../../inc -I../../test/sim \
 *       Ism43362_test.cpp ../src/Ism43362.cpp -o Ism43362_test
 */

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <string>
#include <vector>
#include "Ism43362.h"
#include "SimIsm43362.h"

using namespace eswifi;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// Stands in for xWifi: plain queues, no threads.
struct Host : iNetDeviceHost {
	std::deque<uint8_t> rx[4], tx[4];
	size_t rxCap[4] = {4096, 4096, 4096, 4096};
	std::vector<std::pair<int, SocketEvent>> events;
	std::vector<DeviceEvent> dev;
	std::vector<NetConfig> addrs;
	int resolvedCount = 0, wakes = 0, scannedCount = 0, scanResult = -2;
	bool resolvedOk = false, overrun = false;
	IpAddress resolvedIp;

	size_t rxSpace(uint8_t s) override { return rxCap[s] > rx[s].size() ? rxCap[s] - rx[s].size() : 0; }
	void rxDeliver(uint8_t s, const uint8_t* d, size_t n) override {
		if (n > rxSpace(s)) overrun = true;
		rx[s].insert(rx[s].end(), d, d + n);
	}
	size_t txPending(uint8_t s) override { return tx[s].size(); }
	size_t txTake(uint8_t s, uint8_t* d, size_t max) override {
		size_t n = 0;
		while (n < max && !tx[s].empty()) { d[n++] = tx[s].front(); tx[s].pop_front(); }
		return n;
	}
	void socketEvent(uint8_t s, SocketEvent e) override { events.push_back({s, e}); }
	void deviceEvent(DeviceEvent e) override { dev.push_back(e); }
	void addressChanged(const NetConfig& c) override { addrs.push_back(c); }
	void resolved(bool ok, const IpAddress& ip) override { ++resolvedCount; resolvedOk = ok; resolvedIp = ip; }
	void timeReceived(bool, uint64_t, uint32_t) override {}
	void wakeFromIsr() override { ++wakes; }
	void scanned(int n) override { ++scannedCount; scanResult = n; }

	int count(int s, SocketEvent e) const {
		int n = 0;
		for (auto& p : events) if (p.first == s && p.second == e) ++n;
		return n;
	}
	bool has(int s, SocketEvent e) const { return count(s, e) > 0; }
	int countDev(DeviceEvent e) const {
		int n = 0;
		for (auto d : dev) if (d == e) ++n;
		return n;
	}
	bool hasDev(DeviceEvent e) const { return countDev(e) > 0; }
	std::vector<uint8_t> takeRx(int s) { std::vector<uint8_t> v(rx[s].begin(), rx[s].end()); rx[s].clear(); return v; }
	void send(int s, const std::vector<uint8_t>& v) { tx[s].insert(tx[s].end(), v.begin(), v.end()); }
};

static const IpAddress kEcho(10, 0, 0, 7);
static const IpAddress kOther(10, 0, 0, 8);

struct Rig {
	SimIsm43362 sim;
	Host host;
	std::unique_ptr<Ism43362> chip;
	uint32_t now;
	NetConfig cfg;
	int spins = 0;                       // poll() asking for 0 ms 400 times running

	explicit Rig(Param p = Param(), uint32_t start = 1000) : now(start) {
		chip.reset(new Ism43362(p, sim));
		chip->attach(host);
		cfg.dhcp = true;
		sim.aps.push_back({"home", "correct horse", true});
		sim.aps.push_back({"cafe", "", true});
		sim.dnsTable["example.com"] = IpAddress(93, 184, 216, 34);
		sim.servers.push_back({kEcho, 7, true, {}});
		sim.servers.push_back({kOther, 9, false, {}});
	}
	void run(uint32_t ms) {
		for (uint32_t i = 0; i < ms; ++i, ++now) {
			sim.tick(now);
			int j = 0;
			for (; j < 400 && chip->poll(now) == 0; ++j) {}
			if (j == 400) ++spins;
		}
	}
	template <typename F>
	bool runUntil(uint32_t ms, F cond) {
		for (uint32_t i = 0; i < ms; ++i) {
			if (cond()) return true;
			run(1);
		}
		return cond();
	}
	bool start() {
		chip->configure(cfg);
		return runUntil(3000, [&] { return host.hasDev(DeviceEvent::Ready); });
	}
	bool up(const char* ssid = "home", const char* pass = "correct horse") {
		if (!start()) return false;
		chip->join(ssid, pass);
		return runUntil(5000, [&] { return host.hasDev(DeviceEvent::LinkUp); });
	}
	std::vector<uint8_t> drain(int s, size_t want, uint32_t ms) {
		std::vector<uint8_t> got;
		for (uint32_t i = 0; i < ms && got.size() < want; ++i) {
			run(1);
			auto v = host.takeRx(s);
			got.insert(got.end(), v.begin(), v.end());
		}
		return got;
	}
	void misuseReport() {
		for (auto& m : sim.misuseWhat) std::printf("    misuse: %s\n", m.c_str());
	}
	bool clean() {
		misuseReport();
		return sim.misuse == 0 && spins == 0 && !host.overrun;
	}
};

static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
	std::vector<uint8_t> v(n);
	for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 7 + (i >> 8));
	return v;
}

static void testStartup() {
	std::printf("start-up\n");
	{
		Rig r;
		r.run(100);
		check(r.sim.resets == 0 && !r.host.hasDev(DeviceEvent::Ready), "nothing before configure()");
		check(r.start(), "Ready");
		check(r.sim.resets == 1, "the module reset once");
		check(r.sim.cmds.size() == 2 && r.sim.cmds[0] == "I?" && r.sim.cmds[1] == "Z5", "I? then Z5");
		check(std::strcmp(r.chip->firmware(), "C3.5.2.5.STM") == 0, "firmware from I?");
		const MacAddress& m = r.chip->mac();
		check(m.b[0] == 0xC4 && m.b[1] == 0x7F && m.b[5] == 0x5E, "the MAC from Z5");
		check(!r.chip->linkUp() && r.chip->rssi() == 0, "not joined, RSSI 0");
		check(r.host.wakes > 0, "the bus woke the driver");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r;
		NetConfig s;
		s.dhcp = false;
		s.ip = IpAddress(192, 168, 1, 9);
		r.chip->configure(s);
		r.run(2000);
		check(r.host.hasDev(DeviceEvent::Failed) && !r.host.hasDev(DeviceEvent::Ready) && r.sim.resets == 0,
		      "a static address refused: Failed, nothing started");
	}
	{
		Rig r;
		r.sim.absent = true;
		r.chip->configure(r.cfg);
		r.run(8000);
		check(!r.host.hasDev(DeviceEvent::Ready), "absent: never Ready");
		check(r.host.countDev(DeviceEvent::Failed) >= 2 && r.sim.resets >= 3, "absent: Failed, reset again and again");
		check(r.chip->stats().timeouts >= 2, "counted as timeouts");
		r.sim.absent = false;
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::Ready); }), "then present: Ready by itself");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r;
		r.sim.stuffForever = true;
		r.chip->configure(r.cfg);
		r.run(3000);
		check(!r.host.hasDev(DeviceEvent::Ready) && r.host.hasDev(DeviceEvent::Failed), "a read that never ends: Failed");
		r.sim.stuffForever = false;
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::Ready); }), "then Ready");
	}
	{
		Param p;
		p.readyIrq = false;
		Rig r(p);
		check(r.up(), "without READY's interrupt: polled, joined");
		check(r.clean(), "no misuse");
	}
}

static void testJoin() {
	std::printf("join\n");
	{
		Rig r;
		check(r.up(), "LinkUp");
		check(r.sim.ssidSet() == "home" && r.sim.securitySet() == 4, "C1 home, C3=4 (WPA/WPA2)");
		check(r.sim.count("C2=correct horse") == 1 && r.sim.count("C4=1") == 1 && r.sim.count("C0") == 1, "C2, C4=1, C0");
		check(r.sim.count("C?") == 1, "C? read after joining");
		check(!r.host.addrs.empty(), "addressChanged");
		const NetConfig& a = r.host.addrs.back();
		check(a.ip == IpAddress(192, 168, 1, 50) && a.subnet == IpAddress(255, 255, 255, 0) &&
		      a.gateway == IpAddress(192, 168, 1, 1) && a.dns == IpAddress(192, 168, 1, 1), "address, mask, gateway, DNS");
		r.run(6000);
		check(r.sim.count("CS") >= 1 && r.sim.count("CR") >= 1 && r.chip->rssi() == -47, "CS and CR polled: RSSI -47");
		check(r.sim.count("MR") >= 5, "MR read every second");
		check(r.chip->stats().joins == 1, "one join");
		check(r.clean(), "no misuse, no spinning");
	}
	// C?'s field count after DNS2 isn't known (on the board, 2026-12-08, the
	// address came out as DNS1): fields more or fewer, an SSID and passphrase
	// with commas, DNS1 different from the gateway.
	for (int extra = -2; extra <= 4; ++extra) {
		Rig r;
		r.sim.aps.push_back({"a,b,c", "p,w,1,2,3,4", true});
		r.sim.leaseDns = IpAddress(1, 1, 1, 1);
		r.sim.settingsExtra = extra;
		check(r.up("a,b,c", "p,w,1,2,3,4"), "LinkUp");
		const NetConfig& a = r.host.addrs.back();
		const bool all = a.ip == IpAddress(192, 168, 1, 50) && a.subnet == IpAddress(255, 255, 255, 0) &&
		                 a.gateway == IpAddress(192, 168, 1, 1) && a.dns == IpAddress(1, 1, 1, 1);
		const bool ipOnly = a.ip == IpAddress(192, 168, 1, 50);
		if (extra >= -1) check(all, extra < 0 ? "C? one field short: address, mask, gateway, DNS1 still found"
		                                      : "C? with more fields: address, mask, gateway, DNS1 still found");
		else check(ipOnly, "C? two fields short (DNS1 is the last): C0's address kept");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r;
		check(r.up("cafe", ""), "an open network: LinkUp");
		check(r.sim.count("C2") == 0 && r.sim.securitySet() == 0, "no C2, C3=0");
	}
	{
		Param p;
		p.rejoinMs = 3000;
		Rig r(p);
		check(r.start(), "Ready");
		r.chip->join("home", "wrong");
		check(r.runUntil(4000, [&] { return r.host.hasDev(DeviceEvent::JoinFailed); }), "a wrong passphrase: JoinFailed");
		r.run(10000);
		check(r.sim.count("C0") >= 3 && r.host.countDev(DeviceEvent::JoinFailed) == 1, "tried again and again, reported once");
		r.sim.aps[0].pass = "wrong";
		check(r.runUntil(6000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }), "tried again after rejoinMs: LinkUp");
		check(r.host.countDev(DeviceEvent::JoinFailed) == 1, "no second JoinFailed");
	}
	{
		Rig r;
		check(r.up(), "LinkUp");
		r.chip->leave();
		check(r.runUntil(500, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "leave(): LinkDown");
		check(r.sim.count("CD") == 1 && !r.sim.linked(), "CD sent");
		check(r.host.addrs.back().ip.isZero(), "the address lost");
		r.run(20000);
		check(r.sim.count("C0") == 1, "not joined again");
	}
	{
		Rig r;
		check(r.up(), "LinkUp on home");
		const int resets = r.sim.resets;
		r.chip->join("cafe", "");
		check(r.runUntil(5000, [&] { return r.sim.ssidSet() == "cafe" && r.chip->linkUp(); }), "join() another: left, then joined cafe");
		check(r.host.countDev(DeviceEvent::LinkUp) == 2, "LinkUp again");
		check(r.sim.count("CD") == 0 && r.sim.resets == resets + 1, "left by a module reset, not CD");
		check(r.chip->stats().joinResets == 1 && r.chip->stats().joinsKept == 0, "joinResets 1");
		check(r.clean(), "no misuse, no spinning");
	}
	// The network already joined (the board, 2026-12-17: `wifi join` of it
	// went CD and C0, and every server start was then refused "Already
	// Connected" until the refusal window reset the module): nothing sent,
	// LinkUp again for the caller, the server untouched.
	{
		Rig r;
		r.sim.rejoinStaleSockets = true;
		check(r.up(), "LinkUp on home");
		check(r.chip->listen(0, 80), "listen() 80");
		check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "80 listening");
		const size_t from = r.sim.cmds.size();
		const int resets = r.sim.resets;
		r.chip->join("home", "correct horse");
		check(r.host.countDev(DeviceEvent::LinkUp) == 2, "LinkUp again at once");
		r.run(5000);
		bool joinCmd = false;
		for (size_t i = from; i < r.sim.cmds.size(); ++i)
			if (r.sim.cmds[i][0] == 'C' && r.sim.cmds[i] != "CS" && r.sim.cmds[i] != "CR") joinCmd = true;
		check(!joinCmd && r.sim.resets == resets, "no C1..C0, CD or reset");
		check(r.chip->linkUp() && r.sim.listening(0) && !r.host.has(0, SocketEvent::Failed), "still joined, 80 still listening");
		check(r.chip->stats().joinsKept == 1 && r.chip->stats().joins == 1, "joinsKept 1, one join");
		check(r.host.countDev(DeviceEvent::LinkDown) == 0 && r.host.countDev(DeviceEvent::JoinFailed) == 0, "no LinkDown, no JoinFailed");
		// Its passphrase changed: CD and C0 as before (the same network).
		r.sim.aps[0].pass = "new passphrase";
		r.chip->join("home", "new passphrase");
		check(r.runUntil(5000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 3; }), "a new passphrase: joined again");
		check(r.sim.count("CD") == 1 && r.chip->stats().joinResets == 0, "by CD, no reset");
		check(r.clean(), "no misuse, no spinning");
	}
	// Another network after servers ran: with the module keeping CD's stale
	// sockets (SimIsm43362::rejoinStaleSockets, the board's refusals), the
	// reset leaves none, so the server takes at the first listen.
	{
		Rig r;
		r.sim.rejoinStaleSockets = true;
		r.sim.aps.push_back({"cafe", "cafe pass 123", true});
		check(r.up(), "LinkUp on home");
		check(r.chip->listen(0, 80), "listen() 80");
		check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "80 listening");
		r.chip->join("cafe", "cafe pass 123");
		check(r.runUntil(8000, [&] { return r.sim.ssidSet() == "cafe" && r.chip->linkUp(); }), "joined cafe");
		check(r.host.has(0, SocketEvent::Failed), "the old server failed by the reset");
		check(r.chip->listen(0, 80), "listen() 80 again");
		check(r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Listening) == 2; }), "listening at the first try");
		check(r.sim.staleRefusals == 0 && r.chip->stats().alreadyRefused == 0, "nothing refused");
		check(r.chip->stats().joinResets == 1 && r.chip->stats().staleResets == 0, "one join reset, no stale reset");
		check(r.clean(), "no misuse, no spinning");
	}
	// Not joined yet, nothing run since the reset: join() of another network
	// is a plain join (no reset).
	{
		Rig r;
		r.sim.aps.push_back({"cafe", "cafe pass 123", true});
		check(r.start(), "Ready");
		const int resets = r.sim.resets;
		r.chip->join("cafe", "cafe pass 123");
		check(r.runUntil(5000, [&] { return r.chip->linkUp(); }), "joined cafe");
		check(r.sim.resets == resets && r.chip->stats().joinResets == 0, "no reset");
	}
}

// A0's own setup page (Inventek's manual; the board, 2026-12-08): a phone
// picks a network there, the module joins it as a station and A0 answers.
struct Provisioned {
	int calls = 0;
	std::string ssid, pass;
	int sec = -1;
};

static void testPageJoin() {
	std::printf("A0's setup page\n");
	for (int form = 0; form < 3; ++form) {
		Provisioned got;
		Param p;
		p.apStart = Param::ApStart::A0;
		p.apStartTimeoutMs = 600000;
		p.rejoinMs = 2000;
		p.provisioned = [](void* ctx, const char* ssid, const char* pass, uint8_t sec) {
			auto* g = static_cast<Provisioned*>(ctx);
			++g->calls;
			g->ssid = ssid;
			g->pass = pass;
			g->sec = sec;
		};
		p.provisionedCtx = &got;
		Rig r(p);
		r.sim.a0Silent = true;
		r.sim.aps.push_back({"my,home", "pa,ss word,1", true});   // commas in both
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.sim.a0Silences == 1; }), "A0 sent, waiting for its page");
		r.run(60000);
		check(!r.host.hasDev(DeviceEvent::LinkUp) && !r.host.hasDev(DeviceEvent::Failed), "a minute on: still waiting");
		check(r.sim.pageJoin("my,home", "pa,ss word,1", form == 1,
		                     form == 2 ? "[SOMA][AP DHCP] Assigned 26:F8:3A:C1:4D:1A has 192.168.10.100[EOMA]\r\n" : ""),
		      "a network picked on the page");
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }),
		      form ? "the manual's answer: LinkUp" : "the board's answer: LinkUp");
		check(!r.chip->accessPoint() && r.chip->linkUp(), "a station, not the access point");
		check(!r.host.addrs.empty() && r.host.addrs.back().ip == r.sim.leaseIp &&
		      r.host.addrs.back().subnet == r.sim.leaseMask && r.host.addrs.back().gateway == r.sim.leaseGw,
		      "the network's address, mask and gateway (C? read)");
		check(got.calls == 1 && got.ssid == "my,home" && got.pass == "pa,ss word,1" && got.sec == 4,
		      "provisioned: the SSID, passphrase and security, once");
		check(r.chip->stats().provisioned == 1, "counted");
		const int cs = r.sim.count("CS");
		r.run(12000);
		check(r.sim.count("CS") > cs, "the link polled again (CS) as for any join");
		r.sim.dropLink();
		check(r.runUntil(15000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "a lost link noticed");
		const int c1 = r.sim.count("C1=my,home"), c2 = r.sim.count("C2=pa,ss word,1");
		check(r.runUntil(15000, [&] { return r.chip->linkUp(); }) && c1 == 0 && r.sim.count("C1=my,home") >= 1 &&
		      r.sim.count("C2=pa,ss word,1") > c2 && r.sim.count("A0") == 1,
		      "rejoined that network by C1/C2/C0, not the access point again");
		check(got.calls == 1, "provisioned not called again for a rejoin");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// A wrong passphrase on the page (the board, 2026-12-09): A0 answers
		// ERROR; the driver starts the access point again after rejoinMs, A0
		// included, and the next pick on the page joins.
		Provisioned got;
		Param p;
		p.apStart = Param::ApStart::A0;
		p.apStartTimeoutMs = 600000;
		p.rejoinMs = 10000;
		p.provisioned = [](void* ctx, const char* ssid, const char*, uint8_t) {
			auto* g = static_cast<Provisioned*>(ctx);
			++g->calls;
			g->ssid = ssid;
		};
		p.provisionedCtx = &got;
		Rig r(p);
		r.sim.a0Silent = true;
		r.sim.aps.push_back({"home", "right-pass", true});
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.sim.a0Silences == 1; }), "A0 waiting for its page");
		r.run(30000);
		check(r.sim.pageJoinFails(), "a wrong passphrase on the page");
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::JoinFailed); }) && !r.chip->linkUp(),
		      "A0's ERROR: JoinFailed, no link");
		r.runUntil(20000, [&] { return r.sim.a0Silences == 2; });
		check(r.sim.a0Silences == 2 && r.sim.count("AS=0,L475-setup") == 2,
		      "the access point started again, A0 waiting again");
		check(r.sim.pageJoin("home", "right-pass"), "the right passphrase on the page");
		check(r.runUntil(5000, [&] { return r.chip->linkUp(); }) && !r.chip->accessPoint() && got.calls == 1 &&
		      got.ssid == "home", "joined, a station, provisioned once");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// ST's assumption: A0 answers at once with the access point's own
		// [JOIN] line. That is still the access point, not a page join.
		Provisioned got;
		Param p;
		p.apStart = Param::ApStart::A0;
		p.provisioned = [](void* ctx, const char*, const char*, uint8_t) { ++static_cast<Provisioned*>(ctx)->calls; };
		p.provisionedCtx = &got;
		Rig r(p);
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }) && r.chip->accessPoint() &&
		      got.calls == 0, "A0 with the access point's own [JOIN] line: the access point, nothing provisioned");
	}
}

static void testLinkLoss() {
	std::printf("link loss\n");
	Param p;
	p.rejoinMs = 2000;
	Rig r(p);
	check(r.up(), "LinkUp");
	check(r.chip->connect(0, kEcho, 7, 0), "connect");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.sim.aps[0].online = false;
	r.sim.dropLink();
	check(r.runUntil(6000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "LinkDown within linkPollMs");
	check(r.host.has(0, SocketEvent::Failed), "the connection Failed");
	check(r.chip->stats().linkLosses == 1, "counted");
	r.run(5000);
	check(!r.chip->linkUp(), "the AP gone: not joined");
	check(r.host.countDev(DeviceEvent::JoinFailed) == 0, "no JoinFailed for a rejoin");
	r.sim.aps[0].online = true;
	check(r.runUntil(5000, [&] { return r.chip->linkUp(); }), "the AP back: joined again by itself");
	check(r.clean(), "no misuse, no spinning");
}

static void testDns() {
	std::printf("DNS\n");
	Rig r;
	check(!r.chip->resolve("example.com"), "not configured: refused");
	check(r.up(), "LinkUp");
	check(r.chip->resolve("example.com"), "resolve()");
	check(r.runUntil(500, [&] { return r.host.resolvedCount == 1; }), "answered");
	check(r.host.resolvedOk && r.host.resolvedIp == IpAddress(93, 184, 216, 34), "93.184.216.34");
	check(r.sim.count("D0=example.com") == 1, "D0");
	r.chip->resolve("nowhere.invalid");
	check(r.runUntil(500, [&] { return r.host.resolvedCount == 2; }) && !r.host.resolvedOk, "unknown: not ok");
	r.sim.dnsMs = 100;
	r.chip->resolve("nowhere.invalid");
	check(r.runUntil(500, [&] { return r.sim.count("D0=nowhere") == 2; }), "D0 in flight");
	r.chip->resolve("example.com");
	check(r.runUntil(1000, [&] { return r.host.resolvedCount == 3; }) && r.host.resolvedOk, "a newer request replaces one in flight");
	r.run(200);
	check(r.host.resolvedCount == 3, "one answer only");
}

static void testClient(bool perSocket, bool shortEmpty) {
	std::printf("client, R1/R2/S2 %s%s\n", perSocket ? "per socket" : "once for all",
	            shortEmpty ? ", short empty answers" : "");
	Rig r;
	r.sim.perSocketSettings = perSocket;
	r.sim.shortEmpty = shortEmpty;
	r.host.rxCap[1] = 1000;  // R1 differs between the sockets and changes
	r.host.rxCap[2] = 300;
	check(r.up(), "LinkUp");
	check(r.chip->connect(1, kEcho, 7, 0), "connect()");
	check(r.runUntil(500, [&] { return r.host.has(1, SocketEvent::Connected); }), "Connected");
	check(r.sim.connected(1) && r.sim.count("P3=10.0.0.7") == 1 && r.sim.count("P4=7") == 1 && r.sim.count("P6=1") == 1,
	      "P3, P4, P6=1 on socket 1");
	auto data = pattern(5000, 3);
	r.host.send(1, data);
	auto got = r.drain(1, data.size(), 3000);
	check(got == data, "5000 bytes echoed back whole, in order");
	check(r.sim.servers[0].got == data, "the server got them");
	check(r.sim.count("S3=1200") >= 4, "sent in 1200 byte pieces");
	check(r.chip->stats().txBytes == 5000 && r.chip->stats().rxBytes == 5000, "counted");
	const int s2 = r.sim.count("S2="), r1 = r.sim.count("R1=");
	r.run(1000);
	check(r.sim.count("S2=") == s2 && r.sim.count("R1=") == r1, "S2/R1 not sent again while unchanged");
	// Two more connections at the same time.
	check(r.chip->connect(2, kEcho, 7, 0), "a second connect()");
	check(r.chip->connect(3, kOther, 9, 0), "a third connect()");
	check(r.runUntil(500, [&] { return r.host.has(2, SocketEvent::Connected) && r.host.has(3, SocketEvent::Connected); }),
	      "Connected");
	auto a = pattern(3000, 9), b = pattern(2900, 13), c = pattern(900, 11);
	r.host.send(1, a);
	r.host.send(2, b);
	r.host.send(3, c);
	std::vector<uint8_t> g1, g2;
	for (int i = 0; i < 4000 && (g1.size() < a.size() || g2.size() < b.size()); ++i) {
		r.run(1);
		for (int k = 0; k < 650 && !r.host.rx[1].empty(); ++k) {   // part of it: socket 1's R1 keeps changing
			g1.push_back(r.host.rx[1].front());
			r.host.rx[1].pop_front();
		}
		auto w = r.host.takeRx(2);   // all of it: socket 2's R1 stays 300
		g2.insert(g2.end(), w.begin(), w.end());
	}
	r.run(200);
	if (g1 != a || g2 != b) std::printf("    g1 %zu/%zu g2 %zu/%zu\n", g1.size(), a.size(), g2.size(), b.size());
	check(g1 == a && g2 == b, "sockets 1 and 2 echoed at the same time");
	check(r.sim.servers[1].got == c, "socket 3's data to the other server");
	check(r.host.rx[3].empty(), "nothing back on socket 3");
	// Socket 0 opened after socket 2 set its R1: socket 2's next R0 must
	// not take socket 0's size.
	check(r.chip->connect(0, kEcho, 7, 0), "a fourth connect()");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.run(300);
	auto d = pattern(2000, 17);
	r.host.send(2, d);
	got = r.drain(2, d.size(), 2000);
	check(got == d, "socket 2 again, after socket 0 set its R1");
	r.chip->close(1);
	check(r.runUntil(500, [&] { return r.host.has(1, SocketEvent::Closed); }), "close(): Closed");
	check(r.sim.idleSocket(1), "P6=0: the module's socket stopped");
	check(r.sim.connected(2), "socket 2 still connected");
	check(r.clean(), "no misuse, no spinning, never past rxSpace()");
}

static void testClientFaults() {
	std::printf("client faults\n");
	{
		Rig r;
		check(r.up(), "LinkUp");
		r.chip->connect(0, IpAddress(10, 9, 9, 9), 80, 0);
		check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Failed); }), "nobody there: Failed");
		check(!r.host.has(0, SocketEvent::Connected), "never Connected");
	}
	{
		Rig r;
		check(r.start(), "Ready, not joined");
		check(r.chip->connect(0, kEcho, 7, 0), "connect() taken");
		r.run(1000);
		check(r.host.events.empty() && r.sim.count("P6=1") == 0, "held until there's an address");
		r.chip->join("home", "correct horse");
		check(r.runUntil(5000, [&] { return r.host.has(0, SocketEvent::Connected); }), "then Connected");
	}
	{
		Rig r;
		r.sim.connectMs = 300;
		check(r.up(), "LinkUp");
		r.chip->connect(0, kEcho, 7, 0);
		check(r.runUntil(200, [&] { return r.sim.count("P6=1") == 1; }), "P6=1 sent");
		r.chip->close(0);
		check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Closed); }), "close() during connect: Closed");
		r.run(500);
		check(!r.host.has(0, SocketEvent::Connected), "and no Connected after it");
		check(r.sim.idleSocket(0), "the module's socket stopped");
	}
	for (int form = 0; form < 2; ++form) {
		Rig r;
		if (form) r.sim.closedAnswer = "\r\n\r\n> ";   // the other guess at R0's answer
		check(r.up(), "LinkUp");
		r.chip->connect(0, kEcho, 7, 0);
		check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
		r.sim.remoteClose(0);
		check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Closed); }), "the peer closed: Closed");
		check(!r.host.has(0, SocketEvent::Failed), "not Failed");
		r.chip->connect(0, kEcho, 7, 0);
		check(r.runUntil(500, [&] { return r.host.count(0, SocketEvent::Connected) == 2; }), "the socket reused");
	}
	{
		Rig r;
		check(r.up(), "LinkUp");
		r.chip->connect(0, kEcho, 7, 0);
		check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
		r.sim.remoteSend(0, pattern(300, 1));
		r.sim.remoteClose(0);
		auto got = r.drain(0, 300, 500);
		r.run(200);
		check(got == pattern(300, 1), "data before a close all delivered");
		check(r.host.has(0, SocketEvent::Closed), "then Closed");
	}
}

static void testServer() {
	std::printf("server\n");
	Param p;
	p.acceptPollMs = 10000;  // P? rarely: the accept is seen through MR
	Rig r(p);
	check(r.up(), "LinkUp");
	check(r.chip->listen(3, 8080), "listen()");
	check(r.runUntil(500, [&] { return r.host.has(3, SocketEvent::Listening); }), "Listening");
	check(r.sim.listening(3) && r.sim.count("P2=8080") == 1 && r.sim.count("P5=11") == 1, "P2, P5=11");
	check(r.sim.remoteConnect(8081, IpAddress(192, 168, 1, 77), 50000) < 0, "the wrong port refused");
	check(r.sim.remoteConnect(8080, IpAddress(192, 168, 1, 77), 50000) == 3, "a client connects");
	check(r.runUntil(1500, [&] { return r.host.has(3, SocketEvent::Connected); }), "Connected (MR's Accepted: P? at once)");
	r.run(1500);
	check(r.sim.pendingMessages() == 0 && r.sim.mrRead == 1, "MR's Accepted message read");
	auto req = pattern(2000, 5);
	r.sim.remoteSend(3, req);
	auto got = r.drain(3, req.size(), 2000);
	check(got == req, "2000 bytes from the client");
	auto rep = pattern(2500, 6);
	r.host.send(3, rep);
	r.run(500);
	check(r.sim.takeToPeer(3) == rep, "2500 bytes to it");
	r.sim.remoteClose(3);
	check(r.runUntil(500, [&] { return r.host.has(3, SocketEvent::Closed); }), "it closed: Closed");
	check(r.sim.listening(3) && r.sim.count("P5=10") == 1 && r.sim.count("P5=0") == 0,
	      "P5=10: the client went, the server listens on (ST's flow)");
	r.chip->close(3);   // xClient closes again after the peer's close
	r.run(100);
	check(r.sim.listening(3), "a close() of the closed socket leaves the server");
	check(r.chip->listen(3, 8080), "listen() again");
	check(r.runUntil(500, [&] { return r.host.count(3, SocketEvent::Listening) == 2; }), "Listening");
	check(r.sim.count("P5=11") == 1 && r.sim.count("P2=") == 1, "nothing set up again");
	check(r.sim.remoteConnect(8080, IpAddress(192, 168, 1, 78), 50001) == 3, "another client");
	check(r.runUntil(1500, [&] { return r.host.count(3, SocketEvent::Connected) == 2; }), "Connected");
	r.chip->close(3);
	check(r.runUntil(500, [&] { return r.host.count(3, SocketEvent::Closed) == 3; }), "close(): Closed");
	check(r.sim.listening(3) && r.sim.count("P5=10") == 2, "P5=10 again: still listening");
	check(r.chip->listen(3, 8081), "listen() on another port");
	check(r.runUntil(500, [&] { return r.host.count(3, SocketEvent::Listening) == 3; }), "Listening");
	check(r.sim.count("P5=0") == 1 && r.sim.count("P2=8081") == 1 && r.sim.count("P5=11") == 2,
	      "the kept server stopped (P5=0), the new one set up");
	check(r.sim.remoteConnect(8080, IpAddress(192, 168, 1, 79), 50002) < 0, "8080 no longer taken");
	check(r.chip->listen(3, 8081), "listen() while listening");
	r.chip->close(3);
	check(r.runUntil(500, [&] { return r.host.count(3, SocketEvent::Closed) == 4; }), "close() of a listen: Closed");
	check(r.sim.idleSocket(3) && r.sim.count("P5=0") >= 2, "a listen closed: stopped on the module");
	check(r.clean(), "no misuse, no spinning");
}

// As on the board (2026-12-08): a server stopped and started again for every
// connection took nothing after the third start. ST's flow starts it once
// (P5=11) and ends each connection with P5=10.
static void testServerManyClients() {
	std::printf("a server kept across many clients (ST's P5=11 / P5=10)\n");
	Rig r;
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.serverStarts = 3;
	check(r.up(), "LinkUp");
	int served = 0;
	for (int i = 0; i < 12; ++i) {
		check(r.chip->listen(0, 80), "listen()");
		if (!r.runUntil(500, [&] { return r.host.count(0, SocketEvent::Listening) == i + 1; })) break;
		if (r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(50000 + i)) != 0) break;
		if (!r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == i + 1; })) break;
		auto req = pattern(200, static_cast<uint8_t>(i));
		r.sim.remoteSend(0, req);
		if (r.drain(0, req.size(), 1000) != req) break;
		if (i % 2) r.sim.remoteClose(0);   // the browser closes, or the server does
		r.chip->close(0);
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; })) break;
		++served;
	}
	check(served == 12, "12 clients served one after another");
	check(r.sim.serverStartsSeen == 1 && r.sim.count("P5=0") == 0, "the server started once, never stopped");
	check(r.sim.releases == 12, "each connection ended with P5=10");
	check(r.clean(), "no misuse, no spinning");
}

// The board's module (2026-12-08) hung on a P? sent 1 ms after P5=10 while
// a second browser's connection waited: nothing goes for releaseSettleMs.
static int serveAfterRelease(uint32_t settleMs, Rig& r) {
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.releaseFreezeMs = 100;
	if (!r.up()) return -1;
	int served = 0;
	for (int i = 0; i < 6; ++i) {
		if (!r.chip->listen(0, 80)) break;
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == i + 1; })) break;
		if (r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(50000 + i)) != 0) break;
		if (!r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == i + 1; })) break;
		auto req = pattern(100, static_cast<uint8_t>(i));
		r.sim.remoteSend(0, req);
		if (r.drain(0, req.size(), 1000) != req) break;
		r.chip->close(0);
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; })) break;
		r.run(settleMs + 50);
		++served;
	}
	return served;
}

static void testReleaseSettle() {
	std::printf("quiet after P5=10 (a waiting connection)\n");
	{
		Rig r;
		const int served = serveAfterRelease(300, r);
		check(served == 6, "6 clients served with the default settle");
		check(r.sim.releases == 6 && r.sim.releaseFreezes == 0, "no command inside the window");
		check(r.chip->stats().restarts == 0, "no reset");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Param p;
		p.releaseSettleMs = 0;
		p.peerBackstopMs = 0;   // P? every acceptPollMs: the cadence the hang was seen with
		Rig r(p);
		serveAfterRelease(0, r);
		check(r.sim.releaseFreezes >= 1, "without it the next command hangs the module");
	}
}


// Connections arriving while the server listens, on a module that hangs on a
// P? with an async message unread (a guess at the board's later freezes).
static int serveWithMessages(Rig& r) {
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.peerFreezeWithMsg = true;
	if (!r.up()) return -1;
	int served = 0;
	for (int i = 0; i < 8; ++i) {
		if (!r.chip->listen(0, 80)) break;
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == i + 1; })) break;
		r.run(static_cast<uint32_t>(37 + 113 * i));   // somewhere in the poll cycle
		if (r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(51000 + i)) != 0) break;
		if (!r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == i + 1; })) break;
		r.chip->close(0);
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; })) break;
		++served;
	}
	return served;
}

static void testMsgBeforePeer() {
	std::printf("MR before every P? (ST's WaitServerConnection)\n");
	{
		Rig r;
		check(serveWithMessages(r) == 8, "8 clients served");
		check(r.sim.peerFreezes == 0 && r.chip->stats().restarts == 0, "no P? with a message unread, no reset");
		bool order = true;
		int peers = 0;
		for (size_t i = 0; i < r.sim.cmds.size(); ++i) {
			if (r.sim.cmds[i] != "P?") continue;
			++peers;
			size_t j = i;   // back past a P0 to the MR
			while (j > 0 && r.sim.cmds[j - 1].compare(0, 3, "P0=") == 0) --j;
			if (j == 0 || r.sim.cmds[j - 1] != "MR") order = false;
		}
		check(peers >= 8 && order, "each P? right after an MR (a P0 between allowed)");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Param p;
		p.msgBeforePeer = false;
		p.peerBackstopMs = 0;   // P? every acceptPollMs: the cadence the hang was seen with
		Rig r(p);
		serveWithMessages(r);
		check(r.sim.peerFreezes >= 1, "without it a P? hangs the module");
	}
}

// The board's hangs were P?s left unanswered (16 in its reset logs,
// 2026-12-08..14; no MR or R0 hung): P? only after "Accepted", or every
// peerBackstopMs. Connections at odd moments for a minute; returns the
// slowest accept in ms (-1: one wasn't seen).
static int serveForAMinute(Rig& r, int* servedOut) {
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	int served = 0, slowest = 0;
	if (!r.up()) return -1;
	if (!r.chip->listen(0, 80)) return -1;
	if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 1; })) return -1;
	for (int i = 0; i < 20; ++i) {
		r.run(static_cast<uint32_t>(1000 + 397 * (i % 7)));
		if (r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(52000 + i)) != 0) break;
		int ms = 0;
		while (ms < 5000 && r.host.count(0, SocketEvent::Connected) != i + 1) { r.run(1); ++ms; }
		if (ms >= 5000) break;
		if (ms > slowest) slowest = ms;
		auto req = pattern(64, static_cast<uint8_t>(i));
		r.sim.remoteSend(0, req);
		if (r.drain(0, req.size(), 1000) != req) break;
		r.chip->close(0);
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; })) break;
		if (!r.chip->listen(0, 80)) break;
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == i + 2; })) break;
		++served;
	}
	*servedOut = served;
	return served == 20 ? slowest : -1;
}

static void testPeerOnAccept() {
	std::printf("P? on \"Accepted\" or every peerBackstopMs\n");
	uint32_t legacyPolls = 0;
	{
		Param p;
		p.peerBackstopMs = 0;   // as before: P? every acceptPollMs
		Rig r(p);
		int served = 0;
		const int slowest = serveForAMinute(r, &served);
		legacyPolls = r.chip->stats().peerPolls;
		check(slowest >= 0 && slowest <= 300, "the old way: every client seen within 300 ms");
		std::printf("    the old way: %u P?, slowest accept %d ms\n", static_cast<unsigned>(legacyPolls), slowest);
	}
	{
		Rig r;
		int served = 0;
		const int slowest = serveForAMinute(r, &served);
		const Stats st = r.chip->stats();
		std::printf("    on Accepted: %u P? (%u after Accepted), %d MR, slowest accept %d ms\n",
		            static_cast<unsigned>(st.peerPolls), static_cast<unsigned>(st.peerOnAccept), r.sim.count("MR"), slowest);
		check(served == 20 && slowest >= 0 && slowest <= 300, "20 clients, each seen within 300 ms (MR every 250)");
		check(st.peerOnAccept >= 15, "most P?s after an Accepted (the rest the backstop's, or at a listen taken back)");
		check(st.peerPolls * 4 < legacyPolls, "under a quarter of the old way's P?s");
		bool order = true;
		for (size_t i = 0; i < r.sim.cmds.size(); ++i) {
			if (r.sim.cmds[i] != "P?") continue;
			size_t j = i;
			while (j > 0 && r.sim.cmds[j - 1].compare(0, 3, "P0=") == 0) --j;
			if (j == 0 || r.sim.cmds[j - 1] != "MR") order = false;
		}
		check(order, "each P? still right after an MR");
		check(st.restarts == 0 && r.clean(), "no reset, no misuse, no spinning");
		std::printf("    Accepted in MR %u, ahead of other answers %u\n", static_cast<unsigned>(st.acceptsInMr),
		            static_cast<unsigned>(st.acceptsAhead));
		check(st.acceptsInMr + st.acceptsAhead == 20, "every Accepted counted once, by where it came");
	}
	{
		// The board with P8=6 and PK=1 (2026-12-16): "Accepted <ip>:<the
		// browser's port>", none of our servers' ports. 76 announced, 0 P?
		// after one: the driver had matched that port against port 80.
		Rig r;
		r.sim.acceptPeerPort = true;
		int served = 0;
		const int slowest = serveForAMinute(r, &served);
		const Stats st = r.chip->stats();
		std::printf("    Accepted with the client's port: %u P? (%u after Accepted), slowest accept %d ms\n",
		            static_cast<unsigned>(st.peerPolls), static_cast<unsigned>(st.peerOnAccept), slowest);
		check(served == 20 && slowest >= 0 && slowest <= 300, "the client's port: each seen within 300 ms");
		check(st.peerOnAccept >= 15, "the client's port: most P?s after an Accepted");
		check(st.restarts == 0 && r.clean(), "the client's port: no reset, no misuse");
	}
	{
		// The tap: messages taken off the front of an answer are handed over
		// with it (a.msg), so the board's log can show where "Accepted" came.
		struct Seen { int inMr = 0, ahead = 0; bool bodyClean = true; } seen;
		Param p;
		p.peerBackstopMs = 0;     // P? on its own cadence, MR not before it:
		p.msgBeforePeer = false;  // messages come ahead of P?'s answers too
		p.answerCtx = &seen;
		p.answerTap = [](void* ctx, const Answer& a) {
			Seen& s = *static_cast<Seen*>(ctx);
			const std::string cmd(a.cmd, a.cmdLen), body(a.body, a.bodyLen), msg(a.msg, a.msgLen);
			if (cmd == "MR" && body.find("Accepted") != std::string::npos) ++s.inMr;
			if (cmd != "MR" && msg.find("Accepted") != std::string::npos) ++s.ahead;
			if (cmd != "MR" && body.find("[SOMA]") != std::string::npos) s.bodyClean = false;
		};
		Rig r(p);
		int served = 0;
		serveForAMinute(r, &served);
		const Stats st = r.chip->stats();
		std::printf("    tap: Accepted in MR %d, ahead %d\n", seen.inMr, seen.ahead);
		check(served == 20 && seen.inMr + seen.ahead >= 20, "the tap saw every Accepted, in MR or ahead");
		check(seen.ahead > 0 && st.acceptsAhead > 0, "some came ahead of other answers");
		check(static_cast<uint32_t>(seen.ahead) == st.acceptsAhead, "the tap's ahead ones match the count");
		check(seen.bodyClean, "a message ahead is in a.msg, not in the body");
	}
	{
		// Two Accepted messages in one MR answer: both counted.
		Rig r;
		check(r.up() && r.chip->listen(0, 80), "listening");
		r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 1; });
		r.run(300);
		r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.216:52000");
		r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.217:52001");
		r.run(600);
		check(r.chip->stats().acceptsInMr == 2, "two Accepted in one MR: both counted");
	}
	{
		// The board's module (2026-12-14) never put "Accepted" in MR's answer:
		// every accept waited for the 2 s backstop. At 500 ms: within ~0.6 s,
		// still far fewer P?s than the old way.
		Param p;
		p.peerBackstopMs = 500;
		Rig r(p);
		r.sim.acceptMessages = false;
		int served = 0;
		const int slowest = serveForAMinute(r, &served);
		const uint32_t polls = r.chip->stats().peerPolls;
		std::printf("    backstop 500 ms, no Accepted: %u P?, slowest accept %d ms\n", static_cast<unsigned>(polls), slowest);
		check(served == 20 && slowest >= 0 && slowest <= 800, "every client seen within 800 ms");
		check(polls * 10 < legacyPolls * 6, "under 60 % of the old way's P?s");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r;
		r.sim.acceptMessages = false;   // a module that never says "Accepted"
		int served = 0;
		const int slowest = serveForAMinute(r, &served);
		std::printf("    no Accepted: slowest accept %d ms\n", slowest);
		check(served == 20 && slowest >= 0 && slowest <= 2300, "without Accepted every client still seen, within the backstop");
		check(r.chip->stats().peerOnAccept == 0 && r.clean(), "all by the backstop");
		check(r.chip->stats().acceptsInMr == 0 && r.chip->stats().acceptsAhead == 0, "no Accepted counted");
	}
	{
		// An "Accepted" read while the server's socket served a connection (or
		// after P5=10, before the next listen): P? as soon as it listens again,
		// not at the backstop. Without one: the backstop.
		Rig r;
		r.sim.stopsLikeBoard = true;
		check(r.up() && r.chip->listen(0, 80), "listening");
		r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 1; });
		for (int i = 0; i < 3; ++i) {
			r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(53000 + i));
			r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == i + 1; });
			r.run(400);   // its own Accepted read by now
			if (i == 1) {   // while served (MR every msgPollMs then): read before the close
				r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.217:80");
				r.run(1200);
				check(r.sim.pendingMessages() == 0, "the Accepted read while the connection was served");
			}
			r.chip->close(0);
			r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; });
			r.run(400);
			if (i == 2) r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.217:80");   // after P5=10
			r.run(400);
			const int before = r.sim.count("P?");
			r.chip->listen(0, 80);
			r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == i + 2; });
			r.run(30);
			const bool polled = r.sim.count("P?") > before;
			if (i == 0) check(!polled, "no Accepted while served: no P? at the listen taken back");
			else check(polled, i == 1 ? "an Accepted while served: P? at once when it listens again"
			                          : "an Accepted after P5=10: P? at once when it listens again");
		}
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// A module that hangs on one P? in 60: the old way hangs within the
		// minute, this way not (and the reset still brings it back).
		Param p;
		p.peerBackstopMs = 0;
		Rig r(p);
		r.sim.peerFreezeEvery = 60;
		int served = 0;
		serveForAMinute(r, &served);
		check(r.sim.peerFreezes >= 1 && r.chip->stats().restarts >= 1, "the old way: a P? hung and the module was reset");
	}
	{
		Rig r;
		r.sim.peerFreezeEvery = 60;
		int served = 0;
		check(serveForAMinute(r, &served) >= 0 && r.sim.peerFreezes == 0, "this way: no P? hung in the minute, 20 served");
	}
}

// The old way (keepListening false) on the same module: what the board did.
static void testServerRestartsLeak() {
	std::printf("P5=0 / P5=1 per connection on a module that leaks them\n");
	Param p;
	p.keepListening = false;
	Rig r(p);
	r.sim.stopsLikeBoard = true;
	r.sim.serverStarts = 3;
	check(r.up(), "LinkUp");
	int served = 0;
	for (int i = 0; i < 5; ++i) {
		r.chip->listen(0, 80);
		if (!r.runUntil(500, [&] { return r.host.count(0, SocketEvent::Listening) == i + 1; })) break;
		if (r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), static_cast<uint16_t>(50000 + i)) != 0) break;
		if (!r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == i + 1; })) break;
		r.chip->close(0);
		if (!r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Closed) == i + 1; })) break;
		++served;
	}
	check(served == 3, "three served, then none (the simulator's model of the board)");
	check(r.sim.count("P5=1") >= 4 && r.sim.count("P5=11") == 0, "P5=1 each time");
}

// As on the board (2026-12-08): a time client's set-up on another socket
// sent P5=0, which the module answered "[TCP TSK] Killed", stopping the web
// server's listen. A set-up stops only what its own socket runs.
static void testServerKeptByClients() {
	std::printf("a listen kept while clients come and go (P5=0 stops every server)\n");
	Rig r;
	r.sim.stopsLikeBoard = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen()");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
	for (int i = 0; i < 3; ++i) {
		check(r.chip->connect(1, kEcho, 7, 0), "a client connect()");
		check(r.runUntil(500, [&] { return r.host.count(1, SocketEvent::Connected) == i + 1; }), "Connected");
		auto d = pattern(300, static_cast<uint8_t>(i));
		r.host.send(1, d);
		check(r.drain(1, d.size(), 1000) == d, "echoed");
		r.chip->close(1);
		check(r.runUntil(500, [&] { return r.host.count(1, SocketEvent::Closed) == i + 1; }), "closed");
	}
	check(r.sim.count("P5=0") == 0, "no P5=0: no socket ran a server that needed stopping");
	check(r.sim.listening(0), "the module still listens on socket 0");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50000) == 0, "a browser connects to port 80");
	check(r.runUntil(1500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.sim.remoteClose(0);
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Closed); }), "it closed: Closed");
	check(r.sim.count("P5=0") == 0 && r.sim.count("P5=10") == 1 && r.sim.listening(0),
	      "its connection ended with P5=10, the server listens on");
	// A client on a socket that last ran a server: P5=0 then, not P6=0.
	check(r.chip->listen(2, 81), "listen() on socket 2");
	check(r.runUntil(500, [&] { return r.host.has(2, SocketEvent::Listening); }), "Listening");
	const int p6 = r.sim.count("P6=0");
	check(r.chip->connect(2, kEcho, 7, 0), "socket 2 reused for a client");
	check(r.runUntil(500, [&] { return r.host.has(2, SocketEvent::Connected); }), "Connected");
	check(r.sim.count("P5=0") == 1 && r.sim.count("P6=0") == p6, "its server stopped first, no P6=0");
	check(r.clean(), "no misuse, no spinning");
}

// As on the board: a message waiting for MR came at the start of P?'s answer.
// A comma in a message must not be taken for the fields'.
static void testPeerAfterMessages() {
	std::printf("P? answers that start with messages\n");
	Param p;
	p.msgPollMs = 100000;   // MR not polled: P? alone sees the peer
	Rig r(p);
	r.sim.messagesAhead = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen()");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
	r.run(1000);
	const int before = r.sim.count("P?");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50000) == 0, "a browser connects");
	r.sim.pushMessage("[TCP SVR] note 1,0.0.0.0,3");   // read as the fields: nobody
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	check(r.sim.count("P?") == before + 1, "seen at the first P? after it");
	check(r.sim.pendingMessages() == 0, "the messages went with P?'s answer");
	check(r.clean(), "no misuse, no spinning");
}

// As on the board: a browser's connection taken by the module and gone
// before P? saw it ended the server too; the driver listens again.
static void testServerGoneUnseen() {
	std::printf("a connection gone before P? saw it: listen again\n");
	Rig r;
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.serverOneShot = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen()");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
	r.run(1000);
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 50), 50000) == 0, "a phone connects");
	r.sim.remoteClose(0);   // and gives up at once
	check(!r.sim.listening(0), "the module's server ended with it");
	check(r.runUntil(2000, [&] { return r.sim.listening(0); }), "listening again on the module");
	check(r.chip->stats().relistens == 1, "counted");
	check(!r.host.has(0, SocketEvent::Connected) && !r.host.has(0, SocketEvent::Closed) && !r.host.has(0, SocketEvent::Failed),
	      "nothing reported to the interface");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50001) == 0, "a browser connects");
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	// Another port's Accepted doesn't touch this one.
	check(r.chip->listen(1, 7), "listen() on 7");
	check(r.runUntil(1000, [&] { return r.host.has(1, SocketEvent::Listening); }), "Listening");
	r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.9:81");
	r.run(2000);
	check(r.chip->stats().relistens == 1, "an Accepted for port 81: no listen started again");
	check(r.clean(), "no misuse, no spinning");
}

// As on the board: a message waiting for MR came ahead of a CS answer, which
// was read as "not joined"; the rejoin then got "Already connected!".
static void testMessagesAheadOfLink() {
	std::printf("messages ahead of CS; C0 \"Already connected!\"\n");
	Param p;
	p.msgPollMs = 100000;   // MR not polled: the message goes with the next answer
	Rig r(p);
	r.sim.messagesAhead = true;
	r.sim.stopsLikeBoard = true;
	check(r.up(), "LinkUp");
	r.run(100);
	r.sim.pushMessage("[TCP SVR] Accepted 192.168.1.216:80");
	r.run(12000);   // two CS polls
	check(r.sim.pendingMessages() == 0, "the message went with an answer");
	check(r.chip->stats().linkLosses == 0 && !r.host.hasDev(DeviceEvent::LinkDown), "the link not taken for lost");
	// A CS that does say 0 (the module still joined): C0 answers "Already
	// connected!"; CD, then C0 again.
	r.sim.csZero = 1;
	check(r.runUntil(8000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "LinkDown");
	const int c0 = r.sim.count("C0");
	check(r.runUntil(15000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");
	check(r.sim.count("CD") == 1 && r.sim.count("C0") == c0 + 2, "C0 refused, CD, C0");
	check(r.clean(), "no misuse, no spinning");
}

// The board (2026-12-08): after a rejoin without a reset, about five errors a
// second and no web connections. If the module kept the old server's socket
// (the simulator's leavesServers, a guess), each listen's P5=11 is refused;
// the next set-up must clear it with P5=0 first.
static void testServerAfterRejoin() {
	std::printf("a listen after a rejoin the module kept a server through\n");
	Rig r;
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.leavesServers = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen()");
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
	r.sim.csZero = 1;   // a CS misread: C0 "Already connected!", CD, C0
	check(r.runUntil(8000, [&] { return r.host.has(0, SocketEvent::Failed); }), "the listen Failed with the link");
	check(r.runUntil(15000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");
	// xHttpServer listens again every 200 ms until it takes.
	int tries = 0;
	for (; tries < 20 && r.host.count(0, SocketEvent::Listening) < 2; ++tries) {
		r.chip->listen(0, 80);
		r.runUntil(200, [&] { return r.host.count(0, SocketEvent::Listening) == 2; });
	}
	check(r.host.count(0, SocketEvent::Listening) == 2, "listening again");
	check(tries <= 2, "within one refused start");
	check(r.chip->stats().cleanups == 1 && r.sim.count("P5=0") == 1, "one P5=0 cleared the old server");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50001) == 0, "a browser connects");
	check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.run(3000);
	check(r.sim.count("P5=0") == 1, "no more P5=0 after it");
	check(r.clean(), "no misuse, no spinning");
}

// Without the rejoin: a P5=0 for a leftover stops every server, so another
// socket's listen is failed and listens again.
static void testCleanupFailsOtherServers() {
	std::printf("the leftover P5=0 fails the other servers\n");
	Rig r;
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.leavesServers = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen() 80");
	check(r.chip->listen(1, 7), "listen() 7");
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening) && r.host.has(1, SocketEvent::Listening); }), "both listening");
	r.sim.csZero = 1;
	check(r.runUntil(30000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");
	check(r.host.has(0, SocketEvent::Failed) && r.host.has(1, SocketEvent::Failed), "both Failed with the link");

	r.chip->listen(0, 80);
	check(r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 2; }), "80 listening again after P5=0");
	r.chip->listen(1, 7);
	check(r.runUntil(1000, [&] { return r.host.count(1, SocketEvent::Listening) == 2; }), "7 listening again, no P5=0");
	check(r.sim.count("P5=0") == 1 && r.chip->stats().cleanups == 1, "one P5=0");
	check(r.sim.remoteConnect(7, IpAddress(192, 168, 1, 216), 50002) == 1 &&
	      r.runUntil(2000, [&] { return r.host.has(1, SocketEvent::Connected); }), "7 takes a client");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50003) == 0 &&
	      r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "80 takes a client");
	r.chip->close(0);
	r.chip->close(1);
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Closed) && r.host.has(1, SocketEvent::Closed); }), "both closed");
	r.chip->listen(0, 80);
	check(r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 3; }), "80 listening (kept)");
	// A refused start on socket 2, with 80 listening: the retry's P5=0 stops
	// 80's server too, so it is Failed and must listen again.
	r.sim.plantServer(2, 81);
	r.chip->listen(2, 81);
	check(r.runUntil(1000, [&] { return r.host.has(2, SocketEvent::Failed); }), "81 refused");
	const int f0 = r.host.count(0, SocketEvent::Failed);
	r.chip->listen(2, 81);
	check(r.runUntil(1000, [&] { return r.host.has(2, SocketEvent::Listening); }), "81 listening after P5=0");
	check(r.sim.count("P5=0") == 2 && r.chip->stats().cleanups == 2, "a second P5=0");
	check(r.host.count(0, SocketEvent::Failed) == f0 + 1, "80 Failed by it");
	r.chip->listen(0, 80);
	check(r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 4; }), "80 listening again");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50004) == 0 &&
	      r.runUntil(2000, [&] { return r.host.count(0, SocketEvent::Connected) == 2; }), "80 takes a client again");
	check(r.clean(), "no misuse, no spinning");
}

// The board (2026-12-19, servers on 80 and 502): one browser connection shown
// by P? on both sockets. The second P? to show it resets the module, so the
// connection isn't served and let go twice (after which the board's module
// took no connection for minutes).
static void testDoubleClaim() {
	std::printf("a peer on two sockets resets the module\n");
	Param p;
	p.peerBackstopMs = 500;
	Rig r(p);
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen() 80");
	check(r.chip->listen(1, 502), "listen() 502");
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening) && r.host.has(1, SocketEvent::Listening); }), "both listening");
	// Without the module's mixing, nothing happens.
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 59000) == 0 &&
	      r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "80 takes a client");
	r.run(1500);
	check(!r.host.has(1, SocketEvent::Connected) && r.chip->stats().doubleClaims == 0, "502 sees nothing of it");
	r.chip->close(0);
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Closed); }), "closed");
	r.chip->listen(0, 80);
	check(r.runUntil(1000, [&] { return r.host.count(0, SocketEvent::Listening) == 2; }), "80 listening again");
	// Another client from the same address, a new port: not the same peer.
	check(r.sim.remoteConnect(502, IpAddress(192, 168, 1, 216), 59001) == 1 &&
	      r.runUntil(2000, [&] { return r.host.has(1, SocketEvent::Connected); }), "502 takes a client");
	check(r.chip->stats().doubleClaims == 0, "a new client port is no double claim");
	r.chip->close(1);
	check(r.runUntil(1000, [&] { return r.host.has(1, SocketEvent::Closed); }), "502 closed");
	r.chip->listen(1, 502);
	check(r.runUntil(1000, [&] { return r.host.count(1, SocketEvent::Listening) == 2; }), "502 listening again");

	// The module shows 80's new connection on 502's socket too.
	r.sim.mirrorTo = 1;
	const uint32_t restarts = r.chip->stats().restarts;
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 59332) == 0, "a browser connects to 80");
	check(r.runUntil(3000, [&] { return r.chip->stats().doubleClaims == 1; }), "the second P? to show it: doubleClaims");
	check(r.chip->stats().restarts == restarts + 1, "the module reset");
	check(r.host.count(0, SocketEvent::Connected) + r.host.count(1, SocketEvent::Connected) == 3,
	      "only one socket took it");
	r.sim.mirrorTo = -1;
	check(r.runUntil(30000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");

	// Off: both take it (the old way).
	Param q = p;
	q.doubleClaimMs = 0;
	Rig w(q);
	check(w.up(), "LinkUp (guard off)");
	w.chip->listen(0, 80);
	w.chip->listen(1, 502);
	check(w.runUntil(1000, [&] { return w.host.has(0, SocketEvent::Listening) && w.host.has(1, SocketEvent::Listening); }), "both listening");
	w.sim.mirrorTo = 1;
	check(w.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 59333) == 0, "a browser connects");
	check(w.runUntil(3000, [&] { return w.host.has(0, SocketEvent::Connected) && w.host.has(1, SocketEvent::Connected); }),
	      "guard off: both sockets take it");
	check(w.chip->stats().doubleClaims == 0, "no double claim counted");

	// Let go a moment ago counts too: 80 serves it and lets go (P5=10), then
	// 502's P? shows it.
	Rig x(p);
	check(x.up(), "LinkUp (let go)");
	x.chip->listen(0, 80);
	x.chip->listen(1, 502);
	check(x.runUntil(1000, [&] { return x.host.has(0, SocketEvent::Listening) && x.host.has(1, SocketEvent::Listening); }), "both listening");
	check(x.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 59334) == 0 &&
	      x.runUntil(2000, [&] { return x.host.has(0, SocketEvent::Connected); }), "80 takes a browser");
	x.chip->close(0);
	check(x.runUntil(1000, [&] { return x.host.has(0, SocketEvent::Closed); }), "80 lets it go");
	const uint32_t xr = x.chip->stats().restarts;
	check(x.sim.showPeer(1, IpAddress(192, 168, 1, 216), 59334), "502's socket shows it");
	check(x.runUntil(3000, [&] { return x.chip->stats().doubleClaims == 1; }), "doubleClaims");
	check(x.chip->stats().restarts == xr + 1 && !x.host.has(1, SocketEvent::Connected), "the module reset, 502 didn't take it");
	// After doubleClaimMs it is just a client that came back on that port.
	Rig y(p);
	check(y.up(), "LinkUp (much later)");
	y.chip->listen(0, 80);
	y.chip->listen(1, 502);
	check(y.runUntil(1000, [&] { return y.host.has(0, SocketEvent::Listening) && y.host.has(1, SocketEvent::Listening); }), "both listening");
	check(y.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 59335) == 0 &&
	      y.runUntil(2000, [&] { return y.host.has(0, SocketEvent::Connected); }), "80 takes a browser");
	y.chip->close(0);
	check(y.runUntil(1000, [&] { return y.host.has(0, SocketEvent::Closed); }), "80 lets it go");
	y.run(p.doubleClaimMs + 500);
	check(y.sim.showPeer(1, IpAddress(192, 168, 1, 216), 59335) &&
	      y.runUntil(3000, [&] { return y.host.has(1, SocketEvent::Connected); }), "taken after doubleClaimMs");
	check(y.chip->stats().doubleClaims == 0, "no double claim");
	check(r.clean() && x.clean() && y.clean(), "no misuse, no spinning");
}

static void testBackpressure() {
	std::printf("receive back-pressure\n");
	Rig r;
	r.host.rxCap[0] = 100;
	check(r.up(), "LinkUp");
	r.chip->connect(0, kEcho, 7, 0);
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.run(500);
	auto data = pattern(6000, 2);
	r.sim.remoteSend(0, data);
	std::vector<uint8_t> got;
	size_t most = 0;
	for (int i = 0; i < 6000 && got.size() < data.size(); ++i) {
		r.run(1);
		most = std::max(most, r.host.rx[0].size());
		if (i % 7 == 0) {   // a slow reader: 30 bytes every 7 ms
			for (int k = 0; k < 30 && !r.host.rx[0].empty(); ++k) { got.push_back(r.host.rx[0].front()); r.host.rx[0].pop_front(); }
		}
	}
	check(got == data, "6000 bytes through a 100 byte buffer, in order");
	check(most <= 100 && !r.host.overrun, "never more than rxSpace()");
	check(r.clean(), "no misuse, no spinning");
}

// Each reset reported: the command, where it stuck, and never the passphrase.
static void testFaultTap() {
	std::printf("faultTap: the command and step of each reset\n");
	struct Seen { std::vector<std::string> v; } seen;
	Param p;
	p.faultCtx = &seen;
	p.faultTap = [](void* ctx, const Fault& f) {
		static_cast<Seen*>(ctx)->v.push_back(std::string(f.cmd, f.cmdLen) + " " + f.step + (f.timeout ? " t " : " f ") +
		                                     std::to_string(f.ms) + (f.ready ? " high " : " low ") + std::to_string(f.rises) +
		                                     (f.reset ? "" : " slow"));
	};
	Rig r(p);
	check(r.up(), "LinkUp");
	check(seen.v.empty(), "nothing while all is well");
	r.sim.hang = true;
	check(r.runUntil(8000, [&] { return !seen.v.empty(); }), "a hang reported");
	std::printf("        %s\n", seen.v.empty() ? "" : seen.v[0].c_str());
	check(!seen.v.empty() && seen.v[0].find(" answer t ") != std::string::npos && seen.v[0][0] != ' ',
	      "the command, waiting for its answer, timed out");
	check(!seen.v.empty() && seen.v[0].find(" low 0") != std::string::npos, "READY low, no rise: the module, not a missed edge");
	r.sim.hang = false;
	check(r.runUntil(6000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "joined again");
	const size_t before = seen.v.size();
	r.sim.hangOn = "C2=";
	r.chip->leave();
	r.run(500);
	r.chip->join("home", "correct horse");
	check(r.runUntil(8000, [&] { return seen.v.size() > before; }), "a hang at the passphrase reported");
	bool leaked = false;
	for (auto& x : seen.v) leaked |= x.find("correct") != std::string::npos;
	check(seen.v.size() > before && seen.v[before].compare(0, 4, "C2= ") == 0 && !leaked,
	      "\"C2=\" and never the passphrase");
	r.sim.hangOn.clear();
	r.sim.hang = false;
	// The same for the access point's A2.
	check(r.runUntil(15000, [&] { return r.chip->linkUp(); }), "joined again");
	const size_t before2 = seen.v.size();
	r.sim.hangOn = "A2=";
	r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
	check(r.runUntil(15000, [&] { return seen.v.size() > before2; }), "a hang at the AP's passphrase reported");
	leaked = false;
	for (auto& x : seen.v) leaked |= x.find("k7Qm") != std::string::npos;
	check(seen.v.size() > before2 && seen.v[before2].compare(0, 4, "A2= ") == 0 && !leaked,
	      "\"A2=\" and never the passphrase");
	r.sim.hangOn.clear();
	r.sim.hang = false;
}

// An answer later than slowAnswerMs but in time: reported, not a reset.
static void testSlowAnswer() {
	std::printf("slowAnswerMs: a late answer reported, no reset\n");
	struct Seen { std::vector<Fault> v; } seen;
	Param p;
	p.cmdTimeoutMs = 10000;
	p.slowAnswerMs = 1000;
	p.faultCtx = &seen;
	p.faultTap = [](void* ctx, const Fault& f) { static_cast<Seen*>(ctx)->v.push_back(f); };
	Rig r(p);
	check(r.up(), "LinkUp");
	check(seen.v.empty(), "nothing while all is well");
	const uint32_t restarts = r.chip->stats().restarts;
	r.sim.procMs = 3000;   // every ordinary command answered after 3 s
	check(r.runUntil(10000, [&] { return !seen.v.empty(); }), "a slow answer reported");
	check(!seen.v.empty() && !seen.v[0].reset && !seen.v[0].timeout && seen.v[0].ms >= 3000 && seen.v[0].ms < 3100 &&
	      seen.v[0].rises >= 1, "as slow, about 3000 ms, after a rise");
	r.sim.procMs = 1;
	r.run(3000);
	check(r.chip->stats().restarts == restarts && r.chip->stats().timeouts == 0, "no reset");
	check(r.host.countDev(DeviceEvent::LinkUp) == 1, "the link stayed up");
}

static void testHang() {
	std::printf("the module stops answering\n");
	Rig r;
	check(r.up(), "LinkUp");
	r.chip->connect(3, kEcho, 7, 0);
	r.chip->listen(1, 80);
	check(r.runUntil(500, [&] { return r.host.has(3, SocketEvent::Connected) && r.host.has(1, SocketEvent::Listening); }),
	      "Connected, Listening");
	r.chip->close(1);
	check(r.runUntil(500, [&] { return r.host.has(1, SocketEvent::Closed); }), "the listener closed");
	r.run(200);                  // socket 3 the last selected
	r.sim.hang = true;
	check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::Failed); }), "Failed");
	check(r.host.has(3, SocketEvent::Failed), "the connection Failed");
	check(r.host.hasDev(DeviceEvent::LinkDown) && r.host.addrs.back().ip.isZero(), "LinkDown, address lost");
	r.sim.hang = false;
	check(r.runUntil(6000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "reset, Ready, joined again by itself");
	check(r.sim.resets == 2 && r.chip->stats().restarts == 1, "one restart");
	r.chip->connect(3, kEcho, 7, 0);
	check(r.runUntil(1000, [&] { return r.host.count(3, SocketEvent::Connected) == 2; }), "socket 3 again");
	check(r.sim.connected(3), "on module socket 3 (P0 not assumed across the reset)");
	for (uint8_t i = 0; i < 3; ++i) r.chip->connect(i, kEcho, 7, 0);
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Connected) && r.host.has(2, SocketEvent::Connected); }),
	      "the others too");
	check(r.sim.connected(0) && r.sim.connected(1) && r.sim.connected(2) && r.sim.connected(3),
	      "each on its own module socket (P0 not assumed across the reset)");
	check(r.clean(), "no misuse, no spinning");
}

static void testConfigureAgain() {
	std::printf("configure() again\n");
	Rig r;
	check(r.up(), "LinkUp");
	r.chip->connect(0, kEcho, 7, 0);
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	r.chip->configure(r.cfg);
	check(r.host.has(0, SocketEvent::Failed) && r.host.hasDev(DeviceEvent::LinkDown), "socket Failed, LinkDown");
	check(r.runUntil(6000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "reset, joined again");
	check(r.sim.resets == 2, "the module reset");
}

static void testWrap() {
	std::printf("ms counter wrap\n");
	Rig r(Param(), 0xFFFFFFFFu - 3000);
	check(r.up(), "LinkUp across the wrap");
	r.chip->connect(0, kEcho, 7, 0);
	check(r.runUntil(500, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	auto d = pattern(3000, 8);
	r.host.send(0, d);
	check(r.drain(0, d.size(), 3000) == d, "echo across the wrap");
	r.run(11000);
	check(r.sim.count("CS") >= 2, "link polled after the wrap");
	check(r.clean(), "no misuse, no spinning");
}

static bool macIs(const MacAddress& m, uint8_t a, uint8_t f) { return m.b[0] == a && m.b[5] == f; }

static void scanWorld(SimIsm43362& sim) {
	sim.aps.clear();
	SimIsm43362::Ap home{"home", "correct horse"};
	home.bssid = "A0:11:22:33:44:01"; home.rssi = -50; home.channel = 1; home.security = "WPA2 AES";
	SimIsm43362::Ap cafe{"cafe", ""};
	cafe.bssid = "A0:11:22:33:44:02"; cafe.rssi = -70; cafe.channel = 6; cafe.security = "Open";
	SimIsm43362::Ap odd{"a,b \"c\"", "pw123456"};
	odd.bssid = "a0:11:22:33:44:03"; odd.rssi = -40; odd.channel = 11; odd.security = "WPA WPA2 Mixed";
	SimIsm43362::Ap hid{"secret", "pw123456"};
	hid.bssid = "A0:11:22:33:44:04"; hid.rssi = -30; hid.hidden = true;
	SimIsm43362::Ap old{"old", "pw123456"};
	old.bssid = "A0:11:22:33:44:05"; old.rssi = -80; old.channel = 3; old.security = "WEP";
	sim.aps = {home, cafe, odd, hid, old};
}

struct TapLog {
	std::vector<std::string> cmds, bodies;
	std::vector<int> results;
	std::vector<bool> scans;
	static void tap(void* ctx, const Answer& a) {
		auto* t = static_cast<TapLog*>(ctx);
		t->cmds.emplace_back(a.cmd, a.cmdLen);
		t->bodies.emplace_back(a.body, a.bodyLen);
		t->results.push_back(a.result);
		t->scans.push_back(a.scan);
	}
	int find(const std::string& cmd) const {
		for (size_t i = 0; i < cmds.size(); ++i) if (cmds[i] == cmd) return static_cast<int>(i);
		return -1;
	}
};

// The board's module (2026-12-08): "[SOMA]...[EOMA]" around each line, a line
// feed and "\r\n" before each network after the first in the same answer, an
// answer of only that before OK; and more networks than the old 64-answer
// step limit.
static void testScanSoma() {
	std::printf("scan, as the board's module answers\n");
	for (int mode = 0; mode < 2; ++mode) {
		Rig r;
		if (mode == 1) r.sim.firmware = "C3.5.2.3.BETA9";   // one F0
		scanWorld(r.sim);
		r.sim.somaScan = true;
		check(r.start(), "Ready");
		WifiNetwork out[8];
		r.chip->scan(out, 8);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 4,
		      mode ? "F0: 4 networks through [SOMA]/[EOMA]" : "F0=2: 4 networks through [SOMA]/[EOMA] and the line feed before each");
		check(std::strcmp(out[0].ssid, "a,b \"c\"") == 0 && out[0].channel == 11 && out[1].channel == 1 &&
		      out[2].channel == 6 && out[3].channel == 3, "SSIDs and channels (the channel before [EOMA])");
		check(out[1].security == WifiSecurity::Wpa2 && out[2].security == WifiSecurity::Open, "security");
		check(r.sim.scanMisuse == 0 && r.clean(), "no misuse");
	}
	{
		Rig r;
		r.sim.aps.clear();
		for (int i = 0; i < 60; ++i) {
			char n[16];
			std::snprintf(n, sizeof n, "net%02d", i);
			SimIsm43362::Ap ap{n, "pw123456"};
			char b[20];
			std::snprintf(b, sizeof b, "A0:11:22:33:44:%02X", i);
			ap.bssid = b; ap.rssi = -30 - i; ap.channel = 1 + i % 11; ap.security = "WPA2 AES";
			r.sim.aps.push_back(ap);
		}
		r.sim.somaScan = true;
		check(r.start(), "Ready");
		WifiNetwork out[16];
		r.chip->scan(out, 16);
		check(r.runUntil(20000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 16 &&
		      std::strcmp(out[0].ssid, "net00") == 0 && std::strcmp(out[15].ssid, "net15") == 0,
		      "60 networks: the 16 strongest kept");
		check(r.sim.count("MR") >= 60 && r.clean(), "read to the end");
	}
}

static void testAnswerTap() {
	std::printf("answer tap\n");
	TapLog t;
	Param p;
	p.answerTap = TapLog::tap;
	p.answerCtx = &t;
	Rig r(p);
	scanWorld(r.sim);
	check(r.start(), "Ready");
	const int i = t.find("I?");
	check(i >= 0 && t.results[i] == 0 && t.bodies[i].find(r.sim.firmware) != std::string::npos && !t.scans[i],
	      "I?: OK, its body (the firmware) given, not a scan");
	check(t.find("") >= 0, "the prompt after the reset: no command");
	WifiNetwork out[8];
	const size_t before = t.cmds.size();
	r.chip->scan(out, 8);
	check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 4, "scanned 4");
	int scanAnswers = 0, withLine = 0;
	for (size_t k = before; k < t.cmds.size(); ++k) {
		if (!t.scans[k]) continue;
		++scanAnswers;
		if (t.bodies[k].compare(0, 3, "#00") == 0) ++withLine;
	}
	if (scanAnswers != 6 || withLine != 5) std::printf("    %d answers, %d with a line\n", scanAnswers, withLine);
	check(scanAnswers == 6 && withLine == 5, "F0=2 and every MR of the scan marked, each network's line given");
	r.sim.scanError = true;
	r.chip->scan(out, 8);
	check(r.runUntil(10000, [&] { return r.host.scannedCount > 1; }) && r.host.scanResult == -1, "an ERROR'd scan");
	check(t.results.back() == 1 && t.scans.back() && t.cmds.back() == "F0=2", "its ERROR given, with the command");
	check(r.clean(), "no misuse");

	// An empty SSID: the board's module answered C1= with "ERROR:
	// Insufficient Arguments" (2026-12-08). Never sent.
	const int c1 = r.sim.count("C1");
	r.chip->join("", "whatever passphrase");
	r.run(3000);
	check(r.sim.count("C1") == c1 && !r.host.hasDev(DeviceEvent::JoinFailed), "join(\"\"): nothing sent");

	// The passphrase never reaches the tap, even when C2 is refused and
	// the module repeats it.
	r.sim.passErrorEcho = true;
	const size_t mark = t.cmds.size();
	r.chip->join("home", "correct horse");
	check(r.runUntil(3000, [&] { return r.sim.count("C2") > 0; }), "C2 sent");
	r.run(500);
	bool leaked = false, c2Seen = false;
	for (size_t k = mark; k < t.cmds.size(); ++k) {
		if (t.cmds[k].find("horse") != std::string::npos || t.bodies[k].find("horse") != std::string::npos) leaked = true;
		if (t.cmds[k] == "C2=" && t.results[k] == 1 && t.bodies[k].empty()) c2Seen = true;
	}
	check(c2Seen, "C2's ERROR given as \"C2=\", no body");
	check(!leaked, "the passphrase in no command or body given to the tap");
}

static void testScan() {
	std::printf("scan\n");
	for (int mode = 0; mode < 2; ++mode) {
		Rig r;
		if (mode == 1) r.sim.firmware = "C3.5.2.3.BETA9";   // before 3.5.2.5: one F0 (ST's choice)
		scanWorld(r.sim);
		WifiNetwork out[8];
		check(!r.chip->scan(out, 8), mode ? "old firmware: refused before Ready" : "refused before Ready");
		check(r.start(), "Ready");
		const size_t before = r.sim.cmds.size();
		check(r.chip->scan(out, 8), "a scan started");
		check(!r.chip->scan(out, 8), "a second while it runs: refused");
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scannedCount == 1, "scanned() once");
		check(r.host.scanResult == 4, "4 networks (the hidden one left out)");
		check(std::strcmp(out[0].ssid, "a,b \"c\"") == 0 && std::strcmp(out[1].ssid, "home") == 0 &&
		      std::strcmp(out[2].ssid, "cafe") == 0 && std::strcmp(out[3].ssid, "old") == 0,
		      "strongest first; an SSID with a comma and quotes read whole");
		check(out[0].rssi == -40 && out[1].rssi == -50 && out[2].rssi == -70 && out[3].rssi == -80, "RSSI");
		check(out[0].channel == 11 && out[1].channel == 1 && out[2].channel == 6 && out[3].channel == 3, "channels");
		check(out[0].security == WifiSecurity::WpaWpa2 && out[1].security == WifiSecurity::Wpa2 &&
		      out[2].security == WifiSecurity::Open && out[3].security == WifiSecurity::Wep, "security as ST reads it");
		check(macIs(out[0].bssid, 0xA0, 0x03) && macIs(out[1].bssid, 0xA0, 0x01), "BSSIDs (lower case too)");
		std::vector<std::string> sent(r.sim.cmds.begin() + static_cast<long>(before), r.sim.cmds.end());
		while (!sent.empty() && sent.front() == "MR") sent.erase(sent.begin());   // the message poll, before the scan
		if (mode == 0) {
			bool order = sent.size() == 6 && sent[0] == "F0=2";
			for (size_t i = 1; order && i < 6; ++i) order = sent[i] == "MR";
			check(order, "3.5.2.5: F0=2, then MR for each network and one more for OK");
		} else {
			check(sent.size() == 1 && sent[0] == "F0", "older firmware: one F0");
		}
		check(r.sim.scanMisuse == 0 && r.clean(), "no other command inside the scan; no misuse");
		check(r.chip->scan(out, 2), "again, room for 2");
		check(r.runUntil(10000, [&] { return r.host.scannedCount == 2; }) && r.host.scanResult == 2 &&
		      std::strcmp(out[0].ssid, "a,b \"c\"") == 0 && std::strcmp(out[1].ssid, "home") == 0,
		      "the 2 strongest kept");
	}
	{
		Param p;
		p.scanMode = 1;
		Rig r(p);
		scanWorld(r.sim);
		check(r.start(), "scanMode 1: Ready");
		WifiNetwork out[8];
		r.chip->scan(out, 8);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 4 &&
		      r.sim.cmds.back() == "F0", "scanMode 1: one F0 whatever the firmware");
	}
	{
		Rig r;
		r.sim.firmware = "C3.5.3.0";
		scanWorld(r.sim);
		check(r.start(), "3.5.3.0: Ready");
		WifiNetwork out[8];
		r.chip->scan(out, 8);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 4 &&
		      std::find(r.sim.cmds.begin(), r.sim.cmds.end(), "F0=2") != r.sim.cmds.end(), "3.5.3.0 is newer: F0=2");
	}
	{
		Rig r;
		r.sim.firmware = "C3.5.2.3";
		r.sim.aps.clear();
		for (int i = 0; i < 30; ++i) {   // F0's answer longer than the read buffer
			SimIsm43362::Ap a{std::string("network-with-a-long-name-") + char('A' + i % 26) + std::to_string(i), "pw123456"};
			a.rssi = -90 + i;
			a.bssid = "B0:00:00:00:00:" + std::string(i < 10 ? "0" : "") + std::to_string(i);
			r.sim.aps.push_back(a);
		}
		check(r.start(), "30 networks: Ready");
		std::string all;
		for (auto& l : r.sim.scanLines()) all += l + "\r\n";
		check(all.size() > kRxBuf, "F0's answer is longer than the driver's buffer");
		WifiNetwork out[16];
		r.chip->scan(out, 16);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }), "scanned()");
		bool whole = r.host.scanResult > 5 && r.host.scanResult <= 16;
		for (int i = 0; whole && i < r.host.scanResult; ++i) {
			bool found = false;
			for (auto& a : r.sim.aps) found = found || (a.ssid == out[i].ssid && a.rssi == out[i].rssi);
			whole = found && (i == 0 || out[i].rssi <= out[i - 1].rssi);
		}
		check(whole, "the whole lines that fit, strongest first, none cut");
		check(r.sim.resets == 1 && !r.host.hasDev(DeviceEvent::Failed), "a cut F0 answer isn't a fault");
	}
	{
		Rig r;
		scanWorld(r.sim);
		check(r.up(), "joined");
		WifiNetwork out[8];
		r.chip->scan(out, 8);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 4, "a scan while joined");
		check(r.chip->linkUp() && r.host.countDev(DeviceEvent::LinkDown) == 0, "the link stays up");
		r.chip->resolve("example.com");
		check(r.runUntil(2000, [&] { return r.host.resolvedCount > 0; }) && r.host.resolvedOk, "DNS after it");
		check(r.clean(), "no misuse");
	}
	{
		Rig r;
		scanWorld(r.sim);
		check(r.start(), "Ready");
		WifiNetwork out[8];
		r.chip->join("home", "correct horse");
		r.chip->scan(out, 8);
		check(r.runUntil(15000, [&] { return r.host.scannedCount > 0; }) && r.host.hasDev(DeviceEvent::LinkUp),
		      "scan asked during a join: joined and scanned");
		size_t c0 = 0, f0 = 0;
		for (size_t i = 0; i < r.sim.cmds.size(); ++i) {
			if (r.sim.cmds[i] == "C0") c0 = i;
			if (r.sim.cmds[i] == "F0=2") f0 = i;
		}
		check(c0 > 0 && f0 > c0, "the join's commands first");
	}
	{
		Rig r;
		scanWorld(r.sim);
		SimIsm43362::Ap twin{"twin", "pw123456"};
		twin.bssid = "A0:11:22:33:44:06"; twin.rssi = -50; twin.channel = 2;
		r.sim.aps.push_back(twin);   // after home, as strong
		check(r.start(), "Ready");
		WifiNetwork out[3];
		r.chip->scan(out, 3);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == 3 &&
		      std::strcmp(out[1].ssid, "home") == 0 && std::strcmp(out[2].ssid, "twin") == 0,
		      "equal RSSI: the module's order kept, the weaker ones dropped");
	}
	{
		Rig r;
		scanWorld(r.sim);
		r.sim.scanError = true;
		check(r.start(), "Ready");
		WifiNetwork out[8];
		r.chip->scan(out, 8);
		check(r.runUntil(10000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == -1, "ERROR: scanned(-1)");
		check(r.sim.resets == 1, "not a fault: no reset");
	}
	{
		Rig r;
		scanWorld(r.sim);
		check(r.start(), "Ready");
		WifiNetwork out[8];
		r.sim.hang = true;
		r.chip->scan(out, 8);
		check(r.runUntil(15000, [&] { return r.host.scannedCount > 0; }) && r.host.scanResult == -1,
		      "no answer: scanned(-1) after the scan's timeout");
		check(r.host.hasDev(DeviceEvent::Failed), "and the module is reset");
		r.sim.hang = false;
		check(r.runUntil(5000, [&] { return r.chip->ready(); }) && r.chip->scan(out, 8), "ready again: a new scan taken");
	}
}

struct TestResponder : iUdpResponder {
	int calls = 0;
	IpAddress from;
	uint16_t port = 0;
	std::vector<uint8_t> last;
	size_t respond(const IpAddress& f, uint16_t p, uint8_t* buf, size_t len, size_t cap, uint32_t) override {
		++calls;
		from = f;
		port = p;
		last.assign(buf, buf + len);
		if (len && buf[0] == 'x') return 0;          // nothing to say
		if (len + 1 > cap) return 0;
		std::reverse(buf, buf + len);
		buf[len] = '!';
		return len + 1;
	}
};

// --- the access point --------------------------------------------------------------

static void testAccessPoint() {
	std::printf("access point\n");
	{
		Rig r;
		check(r.start(), "Ready");
		const uint32_t before = static_cast<uint32_t>(r.sim.cmds.size());
		check(r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6), "startAccessPoint() taken");
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }), "LinkUp");
		std::vector<std::string> c;  // the A commands (an MR poll can come between)
		for (size_t i = before; i < r.sim.cmds.size(); ++i)
			if (r.sim.cmds[i][0] == 'A') c.push_back(r.sim.cmds[i]);
		check(c.size() >= 6 && c[0] == "AS=0,L475-setup" && c[1] == "A1=3" && c[2] == "A2=k7Qm2pXa9z" && c[3] == "AC=6" &&
		      c[4] == "AT=2" && c[5] == "AD", "AS, A1=3, A2, AC, AT (ST's order), then AD (Zephyr's)");
		check(r.sim.count("Z6=192.168.10.1") == 1 && r.sim.count("A0") == 0, "Z6 with the address before AD; no A0");
		check(r.sim.apUp() && r.sim.apSsid() == "L475-setup" && r.sim.apSecurity() == 3 && r.sim.apChannel() == 6,
		      "the module's access point is up as asked");
		check(!r.host.addrs.empty() && r.host.addrs.back().ip == IpAddress(192, 168, 10, 1) &&
		      r.host.addrs.back().gateway == IpAddress(192, 168, 10, 1), "the address given by Z6");
		check(r.chip->accessPoint() && r.chip->linkUp() && r.chip->rssi() == 0, "accessPoint(), no RSSI");
		const int cs = r.sim.count("CS"), cr = r.sim.count("CR");
		r.run(20000);
		check(r.sim.count("CS") == cs && r.sim.count("CR") == cr, "no CS or CR on the access point");
		// a phone joins, then opens the setup page
		r.sim.apClientJoin("3A:11:22:33:44:55", IpAddress(192, 168, 10, 2));
		r.run(1500);
		check(r.chip->stats().apAssigned == 1, "[AP DHCP] counted");
		check(r.chip->listen(0, 80), "listen on the access point");
		check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
		check(r.sim.remoteConnect(80, IpAddress(192, 168, 10, 2), 50123) == 0, "the phone connects");
		check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
		r.sim.remoteSend(0, {'G', 'E', 'T'});
		auto got = r.drain(0, 3, 1000);
		check(got.size() == 3 && got[0] == 'G', "its request read");
		// leave(): the module is reset
		const int resets = r.sim.resets;
		r.chip->leave();
		check(r.runUntil(3000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "leave(): LinkDown");
		check(r.sim.resets == resets + 1 && !r.sim.apUp(), "by a module reset");
		check(r.host.has(0, SocketEvent::Failed), "the connection Failed");
		check(r.runUntil(3000, [&] { return r.host.countDev(DeviceEvent::Ready) == 2; }), "Ready again");
		r.run(15000);
		check(!r.chip->linkUp() && !r.chip->accessPoint() && !r.sim.apUp(), "and nothing joined after");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r;
		check(r.start(), "Ready");
		check(!r.chip->startAccessPoint("", "k7Qm2pXa9z", 6), "refused: no SSID");
		check(!r.chip->startAccessPoint("123456789012345678901234567890123", "k7Qm2pXa9z", 6), "refused: 33 characters");
		check(!r.chip->startAccessPoint("x", "short12", 6), "refused: a 7 character passphrase");
		check(!r.chip->startAccessPoint("x", std::string(64, 'a').c_str(), 6), "refused: a 64 character passphrase");
		check(!r.chip->startAccessPoint("x", "k7Qm2pXa9z", 0) && !r.chip->startAccessPoint("x", "k7Qm2pXa9z", 14),
		      "refused: channels 0 and 14");
		check(!r.chip->startAccessPoint("a\rb", "k7Qm2pXa9z", 6), "refused: a control character in the SSID");
		r.run(3000);
		check(r.sim.count("A") == 0 && !r.host.hasDev(DeviceEvent::JoinFailed), "nothing sent, no event");
		check(r.chip->startAccessPoint("open-setup", "", 1), "an open access point taken");
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }), "LinkUp");
		check(r.sim.count("A1=0") == 1 && r.sim.count("A2") == 0, "A1=0 and no A2");
	}
	{
		Rig r;
		check(r.up(), "joined as a station");
		const int resets = r.sim.resets;
		check(r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 11), "then the access point asked");
		check(r.runUntil(8000, [&] { return r.chip->accessPoint(); }), "the access point up");
		check(r.sim.count("CD") == 0 && r.sim.resets == resets + 1, "the network left by a module reset, no CD");
		check(r.host.countDev(DeviceEvent::LinkDown) == 1 && r.host.countDev(DeviceEvent::LinkUp) == 2,
		      "LinkDown, then LinkUp");
		r.chip->join("home", "correct horse");
		check(r.runUntil(8000, [&] { return r.chip->linkUp() && !r.chip->accessPoint(); }), "join(): a station again");
		check(r.sim.resets == resets + 2 && !r.sim.apUp() && r.sim.linked(), "by way of a reset (one in, one out)");
		check(r.host.addrs.back().ip == r.sim.leaseIp, "the network's lease");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// The board (2026-12-08): joined, a web server and a UDP responder
		// running, then the access point. Without a reset the module refused
		// every P5 there ("[TCP  RC] Already Connected").
		Param p;
		TestResponder echo;
		p.responder = &echo;
		p.responderPort = 7;
		Rig r(p);
		check(r.up(), "joined");
		check(r.chip->listen(0, 80) && r.runUntil(3000, [&] { return r.host.has(0, SocketEvent::Listening); }),
		      "a web server on the network");
		check(r.runUntil(3000, [&] { return r.chip->stats().udpStarts >= 1; }), "and the UDP responder");
		const int resets = r.sim.resets;
		check(r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6), "then the access point");
		check(r.runUntil(8000, [&] { return r.chip->accessPoint(); }), "up");
		check(r.sim.resets == resets + 1, "by way of a module reset");
		r.host.events.clear();
		check(r.chip->listen(0, 80) && r.runUntil(3000, [&] { return r.host.has(0, SocketEvent::Listening); }),
		      "the web server listens on the access point");
		check(r.runUntil(3000, [&] { return r.chip->stats().udpStarts >= 2; }), "the UDP responder starts there");
		r.run(5000);
		check(r.sim.apStaleRefusals == 0 && r.chip->stats().errors == 0, "no P5 refused, no ERROR");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// Never joined since the reset: the access point starts at once.
		Rig r;
		check(r.start(), "Ready");
		const int resets = r.sim.resets;
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.chip->accessPoint(); }) && r.sim.resets == resets,
		      "a fresh module: no reset first");
	}
	{
		// ST's A0, answered with its [JOIN] line (as the simulator and
		// ST's ActivateAP have it); then as the board's module did.
		Param p;
		p.apStart = Param::ApStart::A0;
		p.apAddress = IpAddress(10, 9, 8, 7);
		Rig r(p);
		check(r.start(), "Ready");
		check(r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6), "A0: taken");
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }), "A0: LinkUp");
		check(r.sim.count("A0") == 1 && r.sim.count("AD") == 0 && r.sim.count("Z6") == 0, "A0: A0, no Z6 or AD");
		check(r.host.addrs.back().ip == IpAddress(192, 168, 10, 1), "A0: the address from its [JOIN] line");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Param p;
		p.apAddress = IpAddress(10, 9, 8, 7);
		Rig r(p);
		r.sim.adJoinLine = true;
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.host.hasDev(DeviceEvent::LinkUp); }), "AD with a [JOIN] line: LinkUp");
		check(r.sim.count("Z6=10.9.8.7") == 1 && r.host.addrs.back().ip == IpAddress(10, 9, 8, 7),
		      "Z6's address, the one AD's [JOIN] line gives back");
	}
	{
		// The board (C3.5.2.7, 2026-12-08): A0 started the access point and
		// never answered; each time the module was reset after 20 s.
		Param p;
		p.apStart = Param::ApStart::A0;
		Rig r(p);
		r.sim.a0Silent = true;
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(30000, [&] { return r.host.hasDev(DeviceEvent::Failed); }) && r.sim.a0Silences == 1,
		      "a silent A0: Failed and reset");
		check(!r.host.hasDev(DeviceEvent::LinkUp), "no LinkUp");
		// apStartTimeoutMs: minutes for A0 (its own setup page to be used).
		Param q;
		q.apStart = Param::ApStart::A0;
		q.apStartTimeoutMs = 120000;
		Rig w(q);
		w.sim.a0Silent = true;
		check(w.start(), "Ready");
		w.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(!w.runUntil(100000, [&] { return w.host.hasDev(DeviceEvent::Failed); }) && w.sim.a0Silences == 1 &&
		      w.sim.count("A0") == 1, "apStartTimeoutMs 120 s: no reset after 100 s");
		check(w.runUntil(30000, [&] { return w.host.hasDev(DeviceEvent::Failed); }),
		      "apStartTimeoutMs 120 s: reset by 130 s");
		Rig z;
		z.sim.a0Silent = true;
		check(z.start(), "Ready");
		z.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(z.runUntil(5000, [&] { return z.host.hasDev(DeviceEvent::LinkUp); }) && z.sim.a0Silences == 0 &&
		      !z.host.hasDev(DeviceEvent::Failed), "the default (AD) on the same module: up, no reset");
	}
	{
		Rig r;
		check(r.start(), "Ready");
		r.sim.hangOn = "AD";
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(30000, [&] { return r.host.hasDev(DeviceEvent::Failed); }), "AD never answered: Failed");
		r.sim.hangOn.clear();
		r.sim.hang = false;
		check(r.runUntil(10000, [&] { return r.chip->accessPoint(); }), "after the reset the access point comes up");
	}
	{
		std::vector<std::string> taps;
		Param p;
		p.answerTap = [](void* ctx, const Answer& a) {
			static_cast<std::vector<std::string>*>(ctx)->push_back(std::string(a.cmd, a.cmdLen) + "|" + std::string(a.body, a.bodyLen));
		};
		p.answerCtx = &taps;
		Rig r(p);
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.chip->accessPoint(); }), "up");
		bool leak = false, a2 = false;
		for (auto& t : taps) {
			if (t.find("k7Qm2pXa9z") != std::string::npos) leak = true;
			if (t.compare(0, 4, "A2=|") == 0) a2 = true;
		}
		check(a2 && !leak, "the tap sees \"A2=\" and never the passphrase");
	}
}

// --- the UDP responder -------------------------------------------------------------


static void testResponder() {
	std::printf("UDP responder\n");
	{
		Rig plain;
		check(plain.chip->socketCount() == 4, "without one: four sockets");
		check(plain.up(), "joined");
		plain.run(3000);
		check(plain.sim.count("P1=1") == 0, "and no UDP server");
	}
	TestResponder resp;
	Param p;
	p.responder = &resp;
	p.responderPort = 53;
	{
		Rig r(p);
		check(r.chip->socketCount() == 3, "with one: three sockets for the interface");
		check(!r.chip->listen(3, 80) && !r.chip->connect(3, kEcho, 7, 0), "socket 3 refused to the interface");
		check(r.up(), "joined");
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "its server runs");
		check(r.sim.udpServer(3) && r.sim.count("P1=1") == 1 && r.sim.count("P2=53") == 1 && r.sim.count("P5=1") == 1,
		      "P1=1, P2=53, P5=1 on socket 3");
		const IpAddress phone(192, 168, 1, 77);
		r.sim.udpSend(53, phone, 5353, {'a', 'b', 'c'});
		check(r.runUntil(2000, [&] { return !r.sim.udpSent.empty(); }), "a datagram answered");
		check(resp.calls == 1 && resp.from == phone && resp.port == 5353 && resp.last == std::vector<uint8_t>({'a', 'b', 'c'}),
		      "the responder saw the datagram and its sender");
		check(r.sim.udpSent.size() == 1 && r.sim.udpSent[0].to == phone && r.sim.udpSent[0].port == 5353 &&
		      r.sim.udpSent[0].data == std::vector<uint8_t>({'c', 'b', 'a', '!'}), "the reply went back to it");
		check(r.sim.count("P4=5353") == 1 && r.sim.count("P3=192.168.1.77") == 1, "by P4 and P3 (ST's SendDataTo)");
		// nothing to say
		r.sim.udpSend(53, phone, 5353, {'x'});
		r.run(500);
		check(resp.calls == 2 && r.sim.udpSent.size() == 1, "a responder that says nothing: nothing sent");
		// too long
		r.sim.udpSend(53, phone, 5353, std::vector<uint8_t>(600, 'q'));
		r.run(500);
		check(resp.calls == 2 && r.chip->stats().udpDropped == 1, "a 600 byte datagram dropped");
		// several waiting, with TCP traffic at the same time
		check(r.chip->connect(0, kEcho, 7, 0), "connect on socket 0");
		check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
		auto data = pattern(3000, 3);
		r.host.send(0, data);
		for (uint8_t i = 0; i < 3; ++i) r.sim.udpSend(53, IpAddress(192, 168, 1, static_cast<uint8_t>(80 + i)), 1000 + i, {static_cast<uint8_t>('0' + i)});
		auto back = r.drain(0, data.size(), 5000);
		r.run(1000);
		check(back == data, "TCP echo whole meanwhile");
		bool order = r.sim.udpSent.size() == 4;
		for (size_t i = 0; order && i < 3; ++i)
			order = r.sim.udpSent[i + 1].to == IpAddress(192, 168, 1, static_cast<uint8_t>(80 + i)) &&
			        r.sim.udpSent[i + 1].port == 1000 + i && r.sim.udpSent[i + 1].data[0] == '0' + i;
		check(order, "three waiting datagrams answered, each to its sender, in order");
		// MR before every P?
		bool mr = true;
		for (size_t i = 0; i < r.sim.cmds.size(); ++i) {
			if (r.sim.cmds[i] != "P?") continue;
			size_t j = i;
			while (j > 0 && r.sim.cmds[j - 1].compare(0, 3, "P0=") == 0) --j;
			if (j == 0 || r.sim.cmds[j - 1] != "MR") mr = false;
		}
		check(mr, "every P? right after an MR (a P0 between allowed)");
		const Stats st = r.chip->stats();
		check(st.udpIn == 6 && st.udpOut == 4 && st.udpDropped == 1 && st.udpStarts == 1,
		      "counted: 6 in (the 600 byte one too), 4 out, 1 dropped, one start");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		Rig r(p);
		check(r.up(), "joined");
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "running");
		r.sim.dropLink();
		check(r.runUntil(8000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "the network lost");
		check(!r.chip->responderRunning(), "the responder stopped with it");
		check(r.runUntil(20000, [&] { return r.chip->linkUp() && r.chip->responderRunning(); }), "rejoined, running again");
		r.sim.udpSent.clear();
		r.sim.udpSend(53, IpAddress(192, 168, 1, 9), 4000, {'z'});
		check(r.runUntil(2000, [&] { return r.sim.udpSent.size() == 1; }), "and answering");
		check(r.chip->stats().udpStarts == 2, "started twice");
	}
	{
		// leave() and join() again: no reset, and nothing failed on the
		// responder's socket first, so only the lost link says the module's
		// UDP server may live on. Stopped before it starts again.
		Rig r(p);
		check(r.up(), "joined");
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "running");
		const int on = r.sim.count("P5=1"), off = r.sim.count("P5=0");
		r.chip->leave();
		check(r.runUntil(3000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "left");
		r.chip->join("home", "correct horse");
		check(r.runUntil(8000, [&] { return r.chip->linkUp() && r.chip->responderRunning(); }), "joined, running again");
		check(r.sim.count("P5=0") == off + 1 && r.sim.count("P5=1") == on + 1, "one P5=0 first, then one P5=1");
	}
	{
		Rig r(p);
		check(r.up(), "joined");
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "running");
		r.sim.hangOn = "R0";
		check(r.runUntil(10000, [&] { return r.host.hasDev(DeviceEvent::Failed); }), "a hung R0: Failed, reset");
		r.sim.hangOn.clear();
		r.sim.hang = false;
		check(r.runUntil(20000, [&] { return r.chip->linkUp() && r.chip->responderRunning(); }), "after it: joined and running");
		r.sim.udpSent.clear();
		r.sim.udpSend(53, IpAddress(192, 168, 1, 9), 4000, {'z'});
		check(r.runUntil(2000, [&] { return r.sim.udpSent.size() == 1; }), "answering");
	}
	{
		// The captive portal's case: on the module's own access point.
		Rig r(p);
		check(r.start(), "Ready");
		r.chip->startAccessPoint("L475-setup", "k7Qm2pXa9z", 6);
		check(r.runUntil(5000, [&] { return r.chip->accessPoint(); }), "the access point up");
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "the responder on it");
		r.sim.udpSend(53, IpAddress(192, 168, 10, 2), 33000, {'q', 'r'});
		check(r.runUntil(2000, [&] { return r.sim.udpSent.size() == 1; }), "a phone's datagram answered");
		check(r.sim.udpSent[0].to == IpAddress(192, 168, 10, 2) && r.sim.udpSent[0].port == 33000, "to the phone");
		r.chip->leave();
		check(r.runUntil(3000, [&] { return r.host.hasDev(DeviceEvent::LinkDown); }), "left");
		r.run(5000);
		check(!r.chip->responderRunning() && r.sim.count("P5=1") == 1, "the responder not started again without a link");
		check(r.clean(), "no misuse, no spinning");
	}
	{
		// P5=1 refused (a server already there): P5=0 first next time.
		Rig r(p);
		check(r.up(), "joined");
		r.run(1);
		r.sim.hangOn.clear();
		check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "running");
		r.sim.dropLink();                         // the module forgets...
		r.run(1);
		r.sim.aps[0].online = true;
		check(r.runUntil(20000, [&] { return r.chip->responderRunning() && r.chip->stats().udpStarts == 2; }), "back");
		check(r.sim.count("P5=0") >= 1, "a P5=0 before the second start (the server may have lived on)");
	}
}

// The board (2026-12-14, up 99,574 s): an R0 error, a CS misread, C0
// "Already connected!", CD, C0; then every P5=1 (the responder) and P5=11
// (the web server) refused "[TCP  RC] Already Connected", P5=0 between them,
// for good. Now two refusals in a row reset the module, and everything comes
// back: the web server's listen, the responder, a browser.
static void testStaleServersReset() {
	std::printf("servers refused \"Already Connected\" after a rejoin: a reset\n");
	struct Seen { std::vector<std::string> v; } seen;
	TestResponder resp;
	Param p;
	p.responder = &resp;
	p.responderPort = 53;
	p.faultCtx = &seen;
	p.faultTap = [](void* ctx, const Fault& f) {
		static_cast<Seen*>(ctx)->v.push_back(std::string(f.cmd, f.cmdLen) + " " + f.step);
	};
	Rig r(p);
	r.sim.stopsLikeBoard = true;
	r.sim.messagesAhead = true;
	r.sim.rejoinStaleSockets = true;
	check(r.up(), "LinkUp");
	check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "the responder runs");
	check(r.chip->listen(0, 80), "listen()");
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
	r.sim.csZero = 1;   // C0 "Already connected!", CD, C0
	check(r.runUntil(40000, [&] { return r.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");
	check(r.sim.count("CD") == 1, "by CD and C0, no reset");
	// xHttpServer listens again every 200 ms until it takes.
	int tries = 0;
	for (; tries < 100 && r.host.count(0, SocketEvent::Listening) < 2; ++tries) {
		r.chip->listen(0, 80);
		r.runUntil(200, [&] { return r.host.count(0, SocketEvent::Listening) == 2; });
	}
	check(tries < 50, "back within 10 s of the rejoin");
	check(r.sim.staleRefusals >= 2, "the module refused the starts");
	check(r.chip->stats().staleResets == 1, "one module reset for it");
	check(seen.v.size() == 1 && seen.v[0].compare(0, 3, "P5=") == 0 &&
	      seen.v[0].find("answer (Already Connected)") != std::string::npos, "reported to faultTap");
	check(r.host.count(0, SocketEvent::Listening) == 2, "the web server listening again");
	check(r.runUntil(3000, [&] { return r.chip->responderRunning(); }), "the responder again");
	check(r.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50001) == 0, "a browser connects");
	check(r.runUntil(2000, [&] { return r.host.has(0, SocketEvent::Connected); }), "Connected");
	const IpAddress phone(192, 168, 1, 77);
	r.sim.udpSend(53, phone, 5353, {'a'});
	check(r.runUntil(2000, [&] { return !r.sim.udpSent.empty(); }), "a datagram answered");
	r.run(10000);
	check(r.chip->stats().staleResets == 1, "no more resets");
	check(r.clean(), "no misuse, no spinning");

	// One refusal alone (a server planted on another port) still gets the
	// P5=0 and a retry, no reset.
	Rig q;
	q.sim.stopsLikeBoard = true;
	check(q.up(), "LinkUp");
	q.sim.plantServer(2, 81);
	q.chip->listen(2, 81);
	check(q.runUntil(1000, [&] { return q.host.has(2, SocketEvent::Failed); }), "81 refused once");
	q.chip->listen(2, 81);
	check(q.runUntil(1000, [&] { return q.host.has(2, SocketEvent::Listening); }), "81 listening after P5=0");
	check(q.chip->stats().staleResets == 0 && q.chip->stats().restarts == 0, "no reset");

	// staleStartResets 0: the old way, P5=0 and retry for ever.
	Param o;
	o.staleStartResets = 0;
	o.staleWindowCount = 0;
	Rig w(o);
	w.sim.stopsLikeBoard = true;
	w.sim.messagesAhead = true;
	w.sim.rejoinStaleSockets = true;
	check(w.up(), "LinkUp");
	check(w.chip->listen(0, 80), "listen()");
	check(w.runUntil(1000, [&] { return w.host.has(0, SocketEvent::Listening); }), "Listening");
	w.sim.csZero = 1;
	check(w.runUntil(40000, [&] { return w.host.countDev(DeviceEvent::LinkUp) == 2; }), "LinkUp again");
	for (int i = 0; i < 20; ++i) { w.chip->listen(0, 80); w.run(200); }
	check(w.host.count(0, SocketEvent::Listening) == 1 && w.chip->stats().staleResets == 0,
	      "off: refused for good, as on the board");

	// The board, 2026-12-15, under four web clients: the refusals began with
	// the link up (no CS 0, no CD, no rejoin), P5=1 (the responder) and P5=11
	// (the web server) taking turns. A reset must still come.
	{
		Seen seen2;
		Param pb;
		pb.responder = &resp;
		pb.responderPort = 7;
		pb.faultCtx = &seen2;
		pb.faultTap = p.faultTap;
		Rig b(pb);
		b.sim.stopsLikeBoard = true;
		b.sim.messagesAhead = true;
		check(b.up(), "LinkUp");
		check(b.runUntil(3000, [&] { return b.chip->responderRunning(); }), "the responder runs");
		check(b.chip->listen(0, 80), "listen()");
		check(b.runUntil(1000, [&] { return b.host.has(0, SocketEvent::Listening); }), "Listening");
		check(b.sim.remoteConnect(80, IpAddress(192, 168, 1, 216), 50002) == 0, "a browser connects");
		check(b.runUntil(4000, [&] { return b.host.has(0, SocketEvent::Connected); }), "Connected");
		b.sim.staleNow = true;
		// The browser goes; the server's connection fails, xHttpServer closes
		// and listens again every 200 ms.
		b.chip->close(0);
		b.sim.udpSend(7, IpAddress(192, 168, 1, 77), 5353, {'a'});
		for (int i = 0; i < 60 && b.chip->stats().staleResets == 0; ++i) {
			b.chip->listen(0, 80);
			b.run(200);
		}
		std::printf("  (refusals %d, staleResets %u, restarts %u)\n", b.sim.staleRefusals,
		            (unsigned)b.chip->stats().staleResets, (unsigned)b.chip->stats().restarts);
		check(b.chip->stats().staleResets >= 1, "refused with the link up: the module is reset");
	}
	{
		// Only the responder's socket refused; the web server starts fine in
		// between (as the board went on serving pages).
		Param pc;
		pc.responder = &resp;
		pc.responderPort = 7;
		Rig c(pc);
		c.sim.stopsLikeBoard = true;
		c.sim.messagesAhead = true;
		check(c.up(), "LinkUp");
		check(c.runUntil(3000, [&] { return c.chip->responderRunning(); }), "the responder runs");
		check(c.chip->listen(0, 80), "listen()");
		check(c.runUntil(1000, [&] { return c.host.has(0, SocketEvent::Listening); }), "Listening");
		c.sim.staleNow = true;
		c.sim.staleSocket = 3;
		c.sim.udpSend(7, IpAddress(192, 168, 1, 77), 5353, {'a'});
		c.chip->close(0);
		for (int i = 0; i < 100 && c.chip->stats().staleResets == 0; ++i) {
			if (!c.host.has(0, SocketEvent::Listening) || c.host.count(0, SocketEvent::Failed) > 0) c.chip->listen(0, 80);
			c.run(200);
		}
		std::printf("  (responder only: refusals %d, staleResets %u, cleanups %u, listening %d)\n", c.sim.staleRefusals,
		            (unsigned)c.chip->stats().staleResets, (unsigned)c.chip->stats().cleanups,
		            c.host.count(0, SocketEvent::Listening));
		check(c.chip->stats().staleResets >= 1, "the responder refused while the web server starts: still a reset");
	}
	// Each socket's starts refused and taken in turn: the in-a-row count never
	// reaches 2 on any socket, but six refusals within 30 s reset the module.
	for (int window = 1; window >= 0; --window) {
		Param pd;
		pd.responder = &resp;
		pd.responderPort = 7;
		if (!window) pd.staleWindowCount = 0;
		Rig d(pd);
		d.sim.stopsLikeBoard = true;
		d.sim.messagesAhead = true;
		check(d.up(), "LinkUp");
		check(d.runUntil(3000, [&] { return d.chip->responderRunning(); }), "the responder runs");
		check(d.chip->listen(0, 80), "listen()");
		check(d.runUntil(1000, [&] { return d.host.has(0, SocketEvent::Listening); }), "Listening");
		d.sim.staleNow = true;
		d.sim.staleAlternate = true;
		uint32_t firstMs = 0, resetMs = 0;
		d.sim.udpSend(7, IpAddress(192, 168, 1, 77), 5353, {'a'});
		d.chip->close(0);
		for (int i = 0; i < 300 && d.chip->stats().staleResets == 0; ++i) {
			// xHttpServer listens again every 200 ms once its listen ended.
			d.chip->listen(0, 80);
			d.run(200);
			if (firstMs == 0 && d.chip->stats().alreadyRefused > 0) firstMs = d.now;
			if (d.chip->stats().staleResets) resetMs = d.now;
		}
		std::printf("  (in turn, window %s: refusals %d, alreadyRefused %u, staleResets %u, %u ms after the first)\n",
		            window ? "on" : "off", d.sim.staleRefusals, (unsigned)d.chip->stats().alreadyRefused,
		            (unsigned)d.chip->stats().staleResets, resetMs ? resetMs - firstMs : 0);
		check(d.chip->stats().alreadyRefused >= 2, "refusals counted");
		if (window) {
			check(d.chip->stats().staleResets == 1 && resetMs - firstMs <= 30000,
			      "refused in turn with starts between: a reset within the window");
			d.sim.staleNow = false;
			check(d.runUntil(20000, [&] { return d.chip->responderRunning(); }), "the responder back");
		} else {
			check(d.chip->stats().staleResets == 0, "window off: no reset (the hole the board fell in)");
		}
	}
}

// C6.2.1.11's code (Ghidra): "Already Connected" means the selected
// socket's slot is in use, and P5 acts on the socket P0 last selected. A P0
// the module didn't take sends a listen on socket 1 to socket 0's running
// server: refused. The driver sends P0 again, and the listen takes; no reset.
static void testReselectOnAlreadyConnected() {
	std::printf("\"Already Connected\": P0 sent again\n");
	Rig r;
	r.sim.busyAlreadyConnected = true;
	check(r.up(), "LinkUp");
	check(r.chip->listen(0, 80), "listen() 80");
	check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "80 listening");
	r.sim.ignoreSelects = 1;
	const size_t from = r.sim.cmds.size();
	r.chip->listen(1, 81);
	check(r.runUntil(2000, [&] { return r.host.has(1, SocketEvent::Failed); }), "81 refused (went to socket 0)");
	check(r.sim.busyRefusals == 1 && r.chip->stats().alreadyRefused == 1, "refused \"Already Connected\"");
	for (int i = 0; i < 20 && !r.host.has(1, SocketEvent::Listening); ++i) {
		r.chip->listen(1, 81);
		r.run(200);
	}
	std::string seq;
	for (size_t i = from; i < r.sim.cmds.size(); ++i)
		if (r.sim.cmds[i][0] == 'P' && r.sim.cmds[i][1] != '?') seq += r.sim.cmds[i] + " ";
	std::printf("  (%s)\n", seq.c_str());
	check(r.sim.count("P0=1") >= 2, "P0=1 sent again before the retry");
	check(r.host.has(1, SocketEvent::Listening) && r.sim.listening(1), "81 listening on socket 1");
	check(r.chip->stats().staleResets == 0 && r.chip->stats().restarts == 0, "no reset");
}

// The default set-up: P8=1, no PK (Inventek's multi-accept recipe, P8=6 and
// PK=1,3000, wedged the board's server under load, 2026-12-16). The backlog
// and keep-alive are settings (0..6; 0 ms: no PK).
static void testServerSetup() {
	std::printf("server set-up: backlog and keep-alive\n");
	{
		Rig r;
		check(r.up(), "LinkUp");
		check(r.chip->listen(0, 80), "listen()");
		check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
		std::string seq;
		for (auto& c : r.sim.cmds)
			if (c == "P1=0" || c == "P2=80" || c.compare(0, 2, "P8") == 0 || c.compare(0, 2, "PK") == 0 || c.compare(0, 2, "P5") == 0)
				seq += c + " ";
		std::printf("  default (%s)\n", seq.c_str());
		check(seq == "P1=0 P2=80 P8=1 P5=11 ", "default: P8=1, no PK, before P5=11");
		check(r.sim.socketBacklog(0) == 1 && r.sim.socketKeepAlive(0) == 0, "default: on the server's socket");
		check(r.clean(), "no misuse");
	}
	{
		Param p;   // Inventek's recipe, still possible
		p.backlog = 6;
		p.keepAliveMs = 3000;
		Rig r(p);
		check(r.up(), "LinkUp");
		check(r.chip->listen(0, 80), "listen()");
		check(r.runUntil(1000, [&] { return r.host.has(0, SocketEvent::Listening); }), "Listening");
		std::string seq;
		for (auto& c : r.sim.cmds)
			if (c == "P1=0" || c == "P2=80" || c.compare(0, 2, "P8") == 0 || c.compare(0, 2, "PK") == 0 || c.compare(0, 2, "P5") == 0)
				seq += c + " ";
		std::printf("  (%s)\n", seq.c_str());
		check(seq == "P1=0 P2=80 P8=6 PK=1,3000 P5=11 ", "P8=6 and PK=1,3000 before P5=11");
		check(r.sim.socketBacklog(0) == 6 && r.sim.socketKeepAlive(0) == 3000, "on the server's socket");
		check(r.clean(), "no misuse");
	}
	{
		Param p;
		p.backlog = 9;          // past the module's range: 6
		p.keepAliveMs = 0;      // no PK
		Rig r(p);
		check(r.up(), "LinkUp");
		check(r.chip->listen(2, 81), "listen()");
		check(r.runUntil(1000, [&] { return r.host.has(2, SocketEvent::Listening); }), "Listening");
		check(r.sim.count("P8=6") == 1 && r.sim.count("PK") == 0, "backlog held to 6, no PK");
		check(r.sim.socketBacklog(2) == 6 && r.sim.socketKeepAlive(2) == 0, "as the module took them");
	}
	{
		// A client connection sends neither.
		Rig r;
		check(r.up(), "LinkUp");
		check(r.chip->connect(1, kEcho, 7, 0), "connect()");
		check(r.runUntil(3000, [&] { return r.host.has(1, SocketEvent::Connected); }), "Connected");
		check(r.sim.count("P8") == 0 && r.sim.count("PK") == 0, "no P8 or PK for a client");
	}
}

int main() {
	testStartup();
	testJoin();
	testLinkLoss();
	testDns();
	testScan();
	testAnswerTap();
	testScanSoma();
	testClient(true, false);
	testClient(false, false);
	testClient(true, true);
	testClientFaults();
	testServer();
	testServerSetup();
	testServerKeptByClients();
	testServerManyClients();
	testReleaseSettle();
	testMsgBeforePeer();
	testPeerOnAccept();
	testServerRestartsLeak();
	testServerAfterRejoin();
	testStaleServersReset();
	testReselectOnAlreadyConnected();
	testCleanupFailsOtherServers();
	testDoubleClaim();
	testPeerAfterMessages();
	testServerGoneUnseen();
	testMessagesAheadOfLink();
	testBackpressure();
	testHang();
	testFaultTap();
	testSlowAnswer();
	testConfigureAgain();
	testWrap();
	testAccessPoint();
	testPageJoin();
	testResponder();
	std::printf("\n%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
