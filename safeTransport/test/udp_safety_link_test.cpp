// Host test for UdpSafetyLink and SocketDatagramPort.
//
// Part 1, over a simulated port: routes, bundling per address, a full
// bundle, send failures, and what receive() refuses (unknown sources,
// torn or long datagrams, more than its share a poll).
//
// Part 2, over real UDP sockets on 127.0.0.1: a zone controller (an
// e-stop driving monitored contactors, and a lockout/tagout) talking to
// a pendant on its own socket and to two lockout points behind a
// gateway that bundles their frames into one datagram. Built twice: with
// the operating system's sockets (udp_safety_link_test), and with
// INET_SOCKETS_LWIP over lwIP itself (udp_safety_link_lwip_test, when
// CMake is given LWIP_DIR), the socket API the F207 uses.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I.. -I../../iTransport/itransport/inc -I../../iNetTransport/sockets/inc -I../../iRadio/crypto/inc udp_safety_link_test.cpp ../SocketDatagramPort.cpp ../WirelessSafetyFrame.cpp ../EStop.cpp ../LockoutTagout.cpp ../ContactorOutput.cpp ../SafeDevice.cpp -o udp_safety_link_test
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <thread>
#include <vector>
#include "AesCmacSafetyMac.h"
#include "ContactorOutput.h"
#include "EStop.h"
#include "LockoutTagout.h"
#include "SafeInput.h"
#include "SafeInterlock.h"
#include "SocketDatagramPort.h"
#include "UdpSafetyLink.h"
#if defined(INET_SOCKETS_LWIP)
#include <atomic>
#include "lwip/tcpip.h"
#include "lwip/netif.h"
#endif

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

using Packet = std::vector<uint8_t>;
using wsafe::Endpoint;
using wsafe::ipv4;

// ---- part 1: a simulated port ----

class FakePort : public wsafe::iDatagramPort {
public:
    struct Dgram { Endpoint ep; Packet data; };
    std::vector<Dgram> sent;
    std::deque<Dgram>  incoming;
    bool failSend = false;
    int  errorAfter = -1;    // receiveFrom fails once this many have been taken
    int  taken = 0;

    bool sendTo(const Endpoint& to, const uint8_t* d, size_t n) override {
        if (failSend) return false;
        sent.push_back({to, Packet(d, d + n)});
        return true;
    }
    long receiveFrom(uint8_t* buf, size_t cap, Endpoint& from) override {
        if (errorAfter >= 0 && taken >= errorAfter) return -1;
        if (incoming.empty()) return 0;
        Dgram g = incoming.front();
        incoming.pop_front();
        ++taken;
        const size_t n = g.data.size() < cap ? g.data.size() : cap;
        std::memcpy(buf, g.data.data(), n);
        from = g.ep;
        return static_cast<long>(n);
    }
};

static Packet frameFor(uint32_t id, uint32_t seq) {
    static AesCmacSafetyMac mac(reinterpret_cast<const uint8_t*>("0123456789abcdef"));
    wsafe::Frame f;
    f.deviceId = id;
    f.seq = seq;
    Packet p(wsafe::kFrameLen);
    wsafe::encode(f, mac, p.data());
    return p;
}

static void testRoutes() {
    FakePort port;
    UdpSafetyLink<4, 2, 3> link(port);
    const Endpoint gw{ipv4(10, 0, 0, 9), 4000}, dev{ipv4(10, 0, 0, 20), 4000}, other{ipv4(10, 0, 0, 30), 4000};
    CHECK(link.addRoute(1, gw) && link.addRoute(2, gw) && link.addRoute(3, dev));
    CHECK(!link.addRoute(1, dev));                   // already routed
    CHECK(!link.addRoute(4, other));                 // a third address: no room
    CHECK(link.addRoute(4, gw));                     // a known one is fine
    CHECK(!link.addRoute(5, gw));                    // routes full
    CHECK(link.routeCount() == 4 && link.endpointCount() == 2);
    // Removing the last route to an address frees it, and the others
    // keep going to the right place.
    CHECK(link.removeRoute(3));
    CHECK(!link.removeRoute(3));
    CHECK(link.endpointCount() == 1);
    CHECK(link.addRoute(5, other));
    Packet f = frameFor(5, 1);
    CHECK(link.send(5, f.data(), f.size()));
    f = frameFor(1, 1);
    CHECK(link.send(1, f.data(), f.size()));
    link.flush();
    CHECK(port.sent.size() == 2);
    CHECK(port.sent[0].ep == gw && port.sent[1].ep == other);
    CHECK(!link.send(99, f.data(), f.size()) && link.stats().noRoute == 1);
    CHECK(!link.send(1, f.data(), f.size() - 1));   // not a frame
}

static void testBundling() {
    FakePort port;
    UdpSafetyLink<8, 4, 3> link(port);
    const Endpoint gw{ipv4(10, 0, 0, 9), 4000}, dev{ipv4(10, 0, 0, 20), 4001};
    link.addRoute(1, gw); link.addRoute(2, gw); link.addRoute(3, gw); link.addRoute(4, dev);
    // A round: three behind the gateway, one direct.
    for (uint32_t id = 1; id <= 4; ++id) {
        Packet f = frameFor(id, 7);
        CHECK(link.send(id, f.data(), f.size()));
    }
    CHECK(port.sent.empty());                        // nothing until flush()
    link.flush();
    CHECK(port.sent.size() == 2);
    CHECK(port.sent[0].ep == gw && port.sent[0].data.size() == 3 * wsafe::kFrameLen);
    CHECK(port.sent[1].ep == dev && port.sent[1].data.size() == wsafe::kFrameLen);
    // In the order sent, unchanged.
    for (uint32_t id = 1; id <= 3; ++id) {
        Packet f = frameFor(id, 7);
        CHECK(std::memcmp(port.sent[0].data.data() + (id - 1) * wsafe::kFrameLen, f.data(), f.size()) == 0);
    }
    link.flush();
    CHECK(port.sent.size() == 2);                    // nothing waiting: nothing sent
    // A bundle that fills goes at once.
    for (int i = 0; i < 4; ++i) {
        Packet f = frameFor(1, 100 + i);
        CHECK(link.send(1, f.data(), f.size()));
    }
    CHECK(port.sent.size() == 3 && port.sent[2].data.size() == 3 * wsafe::kFrameLen);
    link.flush();
    CHECK(port.sent.size() == 4 && port.sent[3].data.size() == wsafe::kFrameLen);
    CHECK(link.stats().datagramsSent == 4 && link.stats().framesSent == 8);
    // The port refusing: dropped and counted, not kept for later.
    port.failSend = true;
    Packet f = frameFor(4, 1);
    link.send(4, f.data(), f.size());
    link.flush();
    port.failSend = false;
    link.flush();
    CHECK(port.sent.size() == 4 && link.stats().sendFailures == 1);
}

static void testReceive() {
    FakePort port;
    UdpSafetyLink<8, 4, 3> link(port, 5);
    const Endpoint gw{ipv4(10, 0, 0, 9), 4000}, stranger{ipv4(10, 0, 0, 66), 4000};
    link.addRoute(1, gw);
    std::vector<Packet> got;
    auto take = [&](const uint8_t* fr) { got.push_back(Packet(fr, fr + wsafe::kFrameLen)); };

    Packet two = frameFor(1, 1);
    Packet b = frameFor(2, 1);
    two.insert(two.end(), b.begin(), b.end());
    port.incoming.push_back({gw, two});
    port.incoming.push_back({stranger, frameFor(1, 2)});           // not a route's address
    Packet torn = frameFor(1, 3);
    torn.pop_back();
    port.incoming.push_back({gw, torn});                           // not whole frames
    Packet four;
    for (int i = 0; i < 4; ++i) { Packet x = frameFor(1, 10 + i); four.insert(four.end(), x.begin(), x.end()); }
    port.incoming.push_back({gw, four});                           // more than 3 frames
    CHECK(link.receive(take) == 2);
    CHECK(got.size() == 2 && got[0] == frameFor(1, 1) && got[1] == frameFor(2, 1));
    CHECK(link.stats().unknownSource == 1 && link.stats().badLength == 2);
    CHECK(link.stats().datagramsReceived == 4 && link.stats().framesReceived == 2);
    // At most five datagrams a call.
    for (int i = 0; i < 12; ++i) port.incoming.push_back({gw, frameFor(1, 100 + i)});
    got.clear();
    CHECK(link.receive(take) == 5 && port.incoming.size() == 7);
    CHECK(link.receive(take) == 5 && link.receive(take) == 2 && link.receive(take) == 0);
    // An error stops the call and is counted.
    port.incoming.push_back({gw, frameFor(1, 200)});
    port.errorAfter = port.taken;
    CHECK(link.receive(take) == 0 && link.stats().receiveErrors == 1);
}

// ---- part 2: real sockets ----

static const uint32_t kLocalhost = ipv4(127, 0, 0, 1);
static const uint32_t kSession   = 0x5E55A0DD;
static const uint32_t kPendant = 0xE5700001, kPointA = 0x10C0000A, kPointB = 0x10C0000B;
static const uint8_t kKeyPendant[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                        0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
static const uint8_t kKeyA[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t kKeyB[16] = {16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1};

class Switch : public SafeInput {
public:
    explicit Switch(bool s = true) { set(s); }
    void set(bool s) { setSafe1State(s); setSafe2State(s); }
};

class Coil : public SafeOutput {
public:
    bool on = false;
    void setDesiredState(bool s) override { on = s; setSafe1State(s); setSafe2State(s); }
    bool send() override { return true; }
};

// The gateway's side toward its devices (CAN FD, say): frames from the
// devices are collected for the next datagram up.
struct GatewayDown : wsafe::iSafetyLink {
    wsafe::FrameBundle<8> up;
    bool send(uint32_t, const uint8_t* f, size_t) override { return up.add(f); }
};

// lwIP's loopback hands datagrams on in its own thread, so one may
// arrive a tick later than over the operating system's loopback, which
// delivers inside sendto(): ticks of slack for checks on latency.
#if defined(INET_SOCKETS_LWIP)
static const int kSlack = 2;
static void settle() { std::this_thread::sleep_for(std::chrono::microseconds(500)); }
#else
static const int kSlack = 0;
static void settle() {}
#endif

static void testOverSockets() {
    wsafe::Peer::Config peerCfg;
    peerCfg.pollPeriodTicks = 10;
    peerCfg.timeoutTicks = 30;
    wsafe::Responder::Config respCfg;
    respCfg.eventGapTicks = 3;

    // The sockets.
    SocketDatagramPort ctlPort, padPort, gwPort, strangerPort;
    CHECK(ctlPort.open(0, kLocalhost) && padPort.open(0, kLocalhost) && gwPort.open(0, kLocalhost));
    CHECK(strangerPort.open(0, kLocalhost));
    const Endpoint ctlEp{kLocalhost, ctlPort.localPort()};
    const Endpoint padEp{kLocalhost, padPort.localPort()};
    const Endpoint gwEp{kLocalhost, gwPort.localPort()};
    CHECK(ctlEp.port != 0 && padEp.port != 0 && gwEp.port != 0 && padEp.port != gwEp.port);

    // The zone controller.
    UdpSafetyLink<> ctlLink(ctlPort);
    CHECK(ctlLink.addRoute(kPendant, padEp));
    CHECK(ctlLink.addRoute(kPointA, gwEp) && ctlLink.addRoute(kPointB, gwEp));
    AesCmacSafetyMac ctlKeyPendant(kKeyPendant), ctlKeyA(kKeyA), ctlKeyB(kKeyB);
    WirelessEStopReceiver estopRx(ctlLink, kPendant, ctlKeyPendant, kSession, peerCfg);
    LockoutTagout loto(ctlLink, kSession, peerCfg);
    CHECK(loto.addPoint("Cell 4 disconnect", kPointA, ctlKeyA));
    CHECK(loto.addPoint("Cell 4 hydraulics", kPointB, ctlKeyB));
    Coil k1Coil, k2Coil;
    Switch k1Mirror, k2Mirror, resetButton(false);
    ContactorOutput::Config cc;
    cc.pickUpTicks = 5;
    cc.dropOutTicks = 5;
    ContactorOutput contactors(k1Coil, k2Coil, k1Mirror, k2Mirror, cc);
    EStop estop(estopRx.channel1(), estopRx.channel2(), contactors, &resetButton);

    // The pendant, on its own socket.
    UdpSafetyLink<1, 1> padLink(padPort);
    CHECK(padLink.addRoute(kPendant, ctlEp));
    AesCmacSafetyMac padKey(kKeyPendant);
    Switch nc1, nc2;
    WirelessEStopTransmitter pendant(padLink, nc1, nc2, kPendant, 1, padKey, respCfg);
    bool pendantOn = true;

    // The gateway and the two lockout points behind it.
    GatewayDown down;
    AesCmacSafetyMac keyA(kKeyA), keyB(kKeyB);
    Switch a1, a2, b1, b2;
    WirelessLockTransmitter pointA(down, a1, a2, kPointA, 1, keyA, respCfg);
    WirelessLockTransmitter pointB(down, b1, b2, kPointB, 1, keyB, respCfg);
    unsigned gwDatagramsIn = 0, gwDatagramsOut = 0;
    uint8_t buf[512];

    uint32_t now = 0;
    auto tick = [&]() {
        // Pendant.
        if (pendantOn) {
            padLink.receive([&](const uint8_t* f) { pendant.onPacket(f, wsafe::kFrameLen, now); });
            pendant.poll(now);
            padLink.flush();
        }
        // Gateway: frames down unchanged, one datagram up.
        Endpoint from;
        long n;
        while ((n = gwPort.receiveFrom(buf, sizeof buf, from)) > 0) {
            ++gwDatagramsIn;
            wsafe::forEachFrame(buf, static_cast<size_t>(n), [&](const uint8_t* f) {
                pointA.onPacket(f, wsafe::kFrameLen, now);
                pointB.onPacket(f, wsafe::kFrameLen, now);
            });
        }
        pointA.poll(now);
        pointB.poll(now);
        if (down.up.count()) {
            CHECK(gwPort.sendTo(ctlEp, down.up.data(), down.up.size()));
            ++gwDatagramsOut;
            down.up.clear();
        }
        settle();
        // Zone controller.
        ctlLink.receive([&](const uint8_t* f) {
            estopRx.onPacket(f, wsafe::kFrameLen, now);
            loto.onPacket(f, wsafe::kFrameLen, now);
        });
        estopRx.poll(now);
        loto.poll(now);
        ctlLink.flush();
        contactors.poll(now);
        // The contactors follow their coils a tick later.
        k1Mirror.set(!k1Coil.on);
        k2Mirror.set(!k2Coil.on);
        settle();
        ++now;
    };
    auto ticks = [&](int n) { while (n-- > 0) tick(); };
    auto pressReset = [&]() {
        resetButton.set(true); resetButton.set(false);
        loto.reset();
        contactors.reset();
    };

    ticks(30);
    CHECK(estopRx.peer().trusted());
    CHECK(loto.pointState(0) == LockoutTagout::PointState::Released);
    CHECK(loto.pointState(1) == LockoutTagout::PointState::Released);
    CHECK(!k1Coil.on);                                // latched at boot
    pressReset();
    ticks(3);
    CHECK(k1Coil.on && k2Coil.on && contactors.state() == ContactorOutput::State::On);
    CHECK(SafeInterlock::isFullySafe(loto));
    ticks(200);
    CHECK(k1Coil.on && SafeInterlock::isFullySafe(loto));
    // One datagram per round to the gateway for both points, one back.
    CHECK(gwDatagramsIn >= 22 && gwDatagramsIn <= 24);
    CHECK(gwDatagramsOut == gwDatagramsIn);
    CHECK(ctlLink.stats().sendFailures == 0 && ctlLink.stats().badLength == 0);
    CHECK(estopRx.peer().stats().timeouts == 0 && loto.pointPeer(0)->stats().timeouts == 0);
    std::printf("  over UDP: %u datagrams sent, %u received, round trip %u ticks\n",
                ctlLink.stats().datagramsSent, ctlLink.stats().datagramsReceived,
                estopRx.peer().lastRoundTripTicks());

    // E-stop pressed: the coils drop within a tick or two.
    nc1.set(false); nc2.set(false);
    int waited = 0;
    while (k1Coil.on && waited < 10) { tick(); ++waited; }
    CHECK(!k1Coil.on && !k2Coil.on);
    CHECK(waited <= 2 + kSlack);
    nc1.set(true); nc2.set(true);
    ticks(20);
    CHECK(!k1Coil.on);
    pressReset();
    ticks(3);
    CHECK(k1Coil.on);

    // A lock goes on behind the gateway.
    pointB.setHolder(1234);
    b1.set(false); b2.set(false);
    ticks(3);
    CHECK(loto.pointState(1) == LockoutTagout::PointState::Applied && loto.pointHolder(1) == 1234);
    CHECK(!SafeInterlock::isFullySafe(loto));
    pointB.setHolder(0);
    b1.set(true); b2.set(true);
    ticks(25);
    CHECK(loto.reset());

    // Datagrams from a stranger are dropped unread.
    const uint32_t before = ctlLink.stats().unknownSource;
    Packet junk = frameFor(kPendant, 1);
    CHECK(strangerPort.sendTo(ctlEp, junk.data(), junk.size()));
    for (int i = 0; i < 20 && ctlLink.stats().unknownSource == before; ++i) tick();
    CHECK(ctlLink.stats().unknownSource == before + 1);
    CHECK(k1Coil.on);

    // The pendant goes quiet (battery, out of range): the contactors
    // drop at the timeout.
    pendantOn = false;
    waited = 0;
    while (k1Coil.on && waited < 60) { tick(); ++waited; }
    CHECK(!k1Coil.on);
    CHECK(waited >= 20 && waited <= 32 + kSlack);
    CHECK(estopRx.peer().stats().timeouts == 1);
    // Back: it needs fresh answers and a reset.
    pendantOn = true;
    // Stale datagrams queued while it was away are answered as late.
    ticks(25);
    CHECK(!k1Coil.on);
    pressReset();
    ticks(3);
    CHECK(k1Coil.on);
}

int main() {
#if defined(INET_SOCKETS_LWIP)
    std::atomic<bool> up(false);
    tcpip_init([](void* a) { static_cast<std::atomic<bool>*>(a)->store(true); }, &up);
    while (!up.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(netif_find("lo0") != nullptr);
    std::printf("over lwIP's sockets\n");
#else
    std::printf("over the operating system's sockets\n");
#endif
    testRoutes();
    testBundling();
    testReceive();
    testOverSockets();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
