// Host test for the networked e-stop and lockout/tagout: the frame and
// its MAC, the polled, timestamp-echoed protocol (wsafe::Peer and
// wsafe::Responder), WirelessEStopTransmitter/Receiver driving an EStop,
// WirelessLockTransmitters watched by a LockoutTagout, and a gateway
// that bundles frames without changing them. The simulated network can
// lose, hold back, record, replay and forge frames.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I.. -I../../iTransport/itransport/inc -I../../iRadio/crypto/inc wireless_safety_test.cpp ../WirelessSafetyFrame.cpp ../EStop.cpp ../LockoutTagout.cpp ../SafeDevice.cpp ../SafeZone.cpp -o wireless_safety_test
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <vector>
#include "AesCmacSafetyMac.h"
#include "EStop.h"
#include "LockoutTagout.h"
#include "SafeInput.h"
#include "SafeInterlock.h"
#include "SafeOutput.h"
#include "SafeZone.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

using Packet = std::vector<uint8_t>;
using wsafe::Peer;
using wsafe::Responder;

// ---- the simulated network ----

// One direction of a path: packets sent at tick t arrive at t + latency,
// unless lost. `holdUntil` keeps everything sent before it in the
// network until then (an access point's buffer), still in order.
class Wire {
public:
    uint32_t latency = 1;
    bool     on = true;
    unsigned loseEvery = 0;          // lose every n-th packet (0: none)
    uint32_t holdFor = 0;            // extra delay for every packet (buffering)
    std::vector<Packet> recorded;    // everything ever sent, for replays
    unsigned sent = 0;

    void send(const uint8_t* d, size_t n, uint32_t now) {
        Packet p(d, d + n);
        recorded.push_back(p);
        ++sent;
        if (!on || (loseEvery && sent % loseEvery == 0)) return;
        q_.push_back({now + latency + holdFor, p});
    }
    // Hands every packet due by now to fn, oldest first.
    void deliver(uint32_t now, const std::function<void(const Packet&)>& fn) {
        while (!q_.empty() && static_cast<int32_t>(now - q_.front().at) >= 0) {
            Packet p = q_.front().p;
            q_.pop_front();
            fn(p);
        }
    }
    void clear() { q_.clear(); }

private:
    struct Item { uint32_t at; Packet p; };
    std::deque<Item> q_;
};

// A link that puts each frame straight on a wire, one frame a packet.
class WireLink : public wsafe::iSafetyLink {
public:
    Wire*    wire = nullptr;
    uint32_t* now = nullptr;
    bool     refuse = false;
    unsigned flushes = 0;
    bool send(uint32_t, const uint8_t* f, size_t n) override {
        if (refuse) return false;
        wire->send(f, n, *now);
        return true;
    }
    void flush() override { ++flushes; }
};

// The real AES-CMAC, counting how often it runs.
class CountingMac : public wsafe::iSafetyMac {
public:
    explicit CountingMac(const uint8_t key[16]) : mac_(key) {}
    mutable unsigned calls = 0;
    void compute(const uint8_t* d, size_t n, uint8_t tag[wsafe::kMacLen]) const override {
        ++calls;
        mac_.compute(d, n, tag);
    }

private:
    AesCmacSafetyMac mac_;
};

class TestSwitch : public SafeInput {   // a contact or switch, set by the test
public:
    explicit TestSwitch(bool safe = true) { set(safe); }
    void set(bool safe) { setSafe1State(safe); setSafe2State(safe); }
};

class TestOutput : public SafeOutput {
public:
    bool on = false;
    int  writes = 0;
    void setDesiredState(bool safe) override { on = safe; ++writes; setSafe1State(safe); setSafe2State(safe); }
    bool send() override { return true; }
};

static const uint8_t kKeyA[16] = {0x2b, 0x7e, 0x15, 0x16, 0x28, 0xae, 0xd2, 0xa6,
                                  0xab, 0xf7, 0x15, 0x88, 0x09, 0xcf, 0x4f, 0x3c};
static const uint8_t kKeyB[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
static const uint8_t kKeyC[16] = {0xC0, 0xFF, 0xEE, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};

static const uint32_t kSession  = 0x5E55A001;
static const uint32_t kPendant  = 0xE5700001;

// Timing used throughout: polls every 10 ticks, unsafe 30 ticks after
// the newest fresh answer's poll, two fresh answers to trust.
static Peer::Config peerCfg() {
    Peer::Config c;
    c.pollPeriodTicks = 10;
    c.timeoutTicks    = 30;
    c.framesToTrust   = 2;
    c.rxBudgetPerPoll = 8;
    return c;
}
static Responder::Config respCfg() {
    Responder::Config c;
    c.eventRepeats  = 2;
    c.eventGapTicks = 3;
    return c;
}

// ---- the frame ----

static void testAesCmacSafetyMac() {
    // RFC 4493 example 2: the 16 byte message; tag 070a16b4 6b4d4144 ...
    const uint8_t msg[16] = {0x6b, 0xc1, 0xbe, 0xe2, 0x2e, 0x40, 0x9f, 0x96,
                             0xe9, 0x3d, 0x7e, 0x11, 0x73, 0x93, 0x17, 0x2a};
    const uint8_t want[8] = {0x07, 0x0a, 0x16, 0xb4, 0x6b, 0x4d, 0x41, 0x44};
    AesCmacSafetyMac mac(kKeyA);
    uint8_t tag[8];
    mac.compute(msg, sizeof msg, tag);
    CHECK(std::memcmp(tag, want, 8) == 0);
    mac.compute(msg, sizeof msg, tag);   // again, same object: same answer
    CHECK(std::memcmp(tag, want, 8) == 0);
}

static void testFrameLayout() {
    AesCmacSafetyMac mac(kKeyB);
    wsafe::Frame f;
    f.kind = wsafe::Kind::Lock;
    f.flags = 0x02;
    f.deviceId = 0x11223344;
    f.session = 0x01020304;
    f.time = 0xA1A2A3A4;
    f.boot = 0x5566;
    f.seq = 0x778899AA;
    f.holderId = 0xBBCCDDEE;
    uint8_t buf[wsafe::kFrameLen];
    wsafe::encode(f, mac, buf);
    const uint8_t body[26] = {2, 2, 0x02, 0, 0x44, 0x33, 0x22, 0x11, 0x04, 0x03, 0x02, 0x01,
                              0xA4, 0xA3, 0xA2, 0xA1, 0x66, 0x55, 0xAA, 0x99, 0x88, 0x77,
                              0xEE, 0xDD, 0xCC, 0xBB};
    CHECK(wsafe::kFrameLen == 34);
    CHECK(std::memcmp(buf, body, 26) == 0);   // little-endian, as documented
    CHECK(wsafe::verify(buf, sizeof buf, mac));

    wsafe::Frame g;
    CHECK(wsafe::decode(buf, sizeof buf, g));
    CHECK(g.kind == f.kind && g.flags == f.flags && g.deviceId == f.deviceId);
    CHECK(g.session == f.session && g.time == f.time);
    CHECK(g.boot == f.boot && g.seq == f.seq && g.holderId == f.holderId);
    CHECK(!wsafe::decode(buf, sizeof buf - 1, g));   // wrong length

    // Any one bit changed anywhere fails the MAC.
    bool allCaught = true;
    for (size_t i = 0; i < sizeof buf; ++i) {
        for (int bit = 0; bit < 8; ++bit) {
            uint8_t c[wsafe::kFrameLen];
            std::memcpy(c, buf, sizeof c);
            c[i] ^= static_cast<uint8_t>(1u << bit);
            if (wsafe::verify(c, sizeof c, mac)) allCaught = false;
        }
    }
    CHECK(allCaught);
    AesCmacSafetyMac other(kKeyA);
    CHECK(!wsafe::verify(buf, sizeof buf, other));   // another key
    buf[0] = 1;
    CHECK(!wsafe::decode(buf, sizeof buf, g));        // the old version
    buf[0] = 2;
    buf[3] = 1;
    CHECK(!wsafe::decode(buf, sizeof buf, g));        // reserved byte set
}

static void testBundles() {
    AesCmacSafetyMac mac(kKeyB);
    wsafe::FrameBundle<3> b;
    uint8_t f[4][wsafe::kFrameLen];
    for (int i = 0; i < 4; ++i) {
        wsafe::Frame fr;
        fr.deviceId = 100 + i;
        wsafe::encode(fr, mac, f[i]);
    }
    CHECK(b.add(f[0]) && b.add(f[1]) && b.add(f[2]));
    CHECK(!b.add(f[3]) && b.full() && b.count() == 3 && b.size() == 3 * wsafe::kFrameLen);
    std::vector<const uint8_t*> seen;
    CHECK(wsafe::forEachFrame(b.data(), b.size(), [&](const uint8_t* x) { seen.push_back(x); }) == 3);
    CHECK(seen.size() == 3 && std::memcmp(seen[1], f[1], wsafe::kFrameLen) == 0);
    seen.clear();
    CHECK(wsafe::forEachFrame(b.data(), b.size() - 1, [&](const uint8_t* x) { seen.push_back(x); }) == 0);
    CHECK(seen.empty());                               // a torn datagram is refused whole
    CHECK(wsafe::forEachFrame(b.data(), 0, [&](const uint8_t* x) { seen.push_back(x); }) == 0);
    b.clear();
    CHECK(b.count() == 0 && b.size() == 0);
}

// ---- the e-stop ----

struct EStopRig {
    uint32_t now;
    Wire     down, up;             // controller -> pendant, pendant -> controller
    WireLink ctlLink, padLink;
    CountingMac pendantKey{kKeyA};
    CountingMac controllerKey{kKeyA};
    TestSwitch nc1, nc2, resetButton{false};
    WirelessEStopTransmitter tx;
    WirelessEStopReceiver    rx;
    TestOutput out;
    EStop      estop;
    std::vector<Peer::Result>             results;
    std::vector<Responder::PollResult>    pollResults;

    explicit EStopRig(uint32_t start = 0, uint16_t boot = 7, uint32_t session = kSession)
        : now(start),
          tx(padLink, nc1, nc2, kPendant, boot, pendantKey, respCfg()),
          rx(ctlLink, kPendant, controllerKey, session, peerCfg()),
          estop(rx.channel1(), rx.channel2(), out, &resetButton) {
        ctlLink.wire = &down; ctlLink.now = &now;
        padLink.wire = &up;   padLink.now = &now;
    }
    void deliverDown() {
        down.deliver(now, [&](const Packet& p) { pollResults.push_back(tx.onPacket(p.data(), p.size(), now)); });
    }
    void deliverUp() {
        up.deliver(now, [&](const Packet& p) { results.push_back(rx.onPacket(p.data(), p.size(), now)); });
    }
    // One tick: what arrived, the pendant, the controller.
    void step() {
        deliverDown();
        tx.poll(now);
        deliverUp();
        rx.poll(now);
        ++now;
    }
    void steps(int n) { while (n-- > 0) step(); }
    void pressReset() { resetButton.set(true); resetButton.set(false); }
    void press() { nc1.set(false); nc2.set(false); }
    void release() { nc1.set(true); nc2.set(true); }
    bool on() const { return out.on; }
    // Up and running, reset done.
    void start() { steps(25); pressReset(); }
    // A frame the pendant never sent, with the given key.
    Packet forge(const wsafe::iSafetyMac& mac, uint8_t flags, uint32_t session, uint32_t time,
                 uint16_t boot, uint32_t seq, wsafe::Kind kind = wsafe::Kind::EStop) {
        wsafe::Frame f;
        f.kind = kind; f.flags = flags; f.deviceId = kPendant;
        f.session = session; f.time = time; f.boot = boot; f.seq = seq;
        Packet p(wsafe::kFrameLen);
        wsafe::encode(f, mac, p.data());
        return p;
    }
};

static void testEStopBootAndReset() {
    EStopRig r;
    CHECK(!r.on() && r.out.writes == 1);     // driven off at construction
    r.step();                                // poll sent at 0, arrives at 1
    CHECK(r.rx.peer().stats().pollsSent == 1);
    r.step();                                // answered at 1, arrives at 2
    r.step();
    CHECK(r.rx.peer().stats().accepted == 1);
    CHECK(!r.rx.peer().trusted());           // one answer: not yet
    r.pressReset();
    CHECK(!r.on());
    r.steps(10);                             // the second poll's answer
    CHECK(r.rx.peer().trusted());
    CHECK(r.rx.channel1().GetSafe1State() && r.rx.channel2().GetSafe1State());
    CHECK(!r.on());                          // boot is latched
    CHECK(r.rx.peer().lastRoundTripTicks() == 2);
    r.pressReset();
    CHECK(r.on());
    r.steps(1000);
    CHECK(r.on());
    const Peer::Stats& s = r.rx.peer().stats();
    CHECK(s.timeouts == 0 && s.lost == 0 && s.badMacs == 0 && s.late == 0 && s.stale == 0);
    // The pendant sends only answers: one a poll, nothing of its own.
    CHECK(r.tx.responder().framesSent() == r.rx.peer().stats().pollsSent);
    CHECK(r.pendantKey.calls == r.tx.responder().pollsHeard() + r.tx.responder().framesSent());
}

static void testEStopPressIsImmediate() {
    EStopRig r;
    r.start();
    CHECK(r.on());
    r.steps(4);                              // mid poll period
    const unsigned before = r.up.sent;
    r.press();
    r.step();                                // sent at once, arrives next tick
    CHECK(r.up.sent == before + 1);
    r.step();
    CHECK(!r.on());                          // one packet's latency, not a poll period
    r.release();
    r.steps(30);
    CHECK(!r.on());                          // no restart by itself
    r.pressReset();
    CHECK(r.on());
    // The repeat: two frames for one press, the second eventGapTicks later.
    r.steps(4);
    const unsigned b2 = r.up.sent;
    r.press();
    r.steps(4);
    CHECK(r.up.sent == b2 + 2);
}

static void testEStopPressLost() {
    EStopRig r;
    r.start();
    r.steps(1);                              // just after a poll went out (at 30)
    r.up.on = false;                         // the press and its repeat are lost
    r.press();
    r.steps(5);
    CHECK(r.on());                           // nothing got through yet
    r.up.on = true;
    r.steps(10);                             // the next poll's answer carries it
    CHECK(!r.on());
}

static void testEStopOneContactWelded() {
    EStopRig r;
    r.start();
    r.nc2.set(false);                        // only one contact opens
    r.steps(2);
    CHECK(!r.on());
    CHECK(r.rx.channel1().GetSafe1State() && !r.rx.channel2().GetSafe1State());
    r.pressReset();
    CHECK(!r.on());                          // can't reset while they disagree
}

static void testEStopSilence(uint32_t start) {
    EStopRig r(start);
    r.start();
    CHECK(r.on());
    r.up.on = false;                         // out of range / jammed
    r.down.on = false;
    // The newest fresh answer echoed the poll at start+20.
    r.steps(25);                             // up to start+49: 29 ticks after that poll
    CHECK(r.on());
    r.steps(2);
    CHECK(!r.on());                          // 31 ticks: past the timeout
    CHECK(!r.rx.channel1().GetSafe1State() && !r.rx.channel2().GetSafe1State());
    CHECK(r.rx.peer().stats().timeouts == 1);
    r.up.on = true;
    r.down.on = true;
    r.steps(12);
    r.pressReset();
    CHECK(!r.on());                          // one fresh answer since: not yet
    r.steps(10);
    r.pressReset();
    CHECK(r.on());
}

static void testEStopLossTolerated() {
    EStopRig r;
    r.up.loseEvery = 2;                      // every other answer lost
    r.steps(50);
    r.pressReset();
    CHECK(r.on());
    r.steps(1000);
    CHECK(r.on());
    CHECK(r.rx.peer().stats().lost >= 45);
    CHECK(r.rx.peer().stats().timeouts == 0);
}

// The case a one-way heartbeat can't see: frames keep arriving, in
// order and authentic, but the network is holding them back.
static void testEStopDelayedFramesAreLate() {
    EStopRig r;
    r.start();
    CHECK(r.on());
    r.up.holdFor = 40;                       // an access point buffering 40 ticks
    r.steps(100);
    CHECK(!r.on());                          // every answer arrives > 30 ticks after its poll
    CHECK(r.rx.peer().stats().late > 0);
    CHECK(r.rx.peer().stats().timeouts == 1);
    // A modest delay inside the timeout is fine.
    r.up.holdFor = 15;
    r.steps(60);
    r.pressReset();
    CHECK(r.on());
    CHECK(r.rx.peer().lastRoundTripTicks() == 17);
    // Delayed on the way out instead: same thing.
    r.up.holdFor = 0;
    r.down.holdFor = 40;
    r.steps(100);
    CHECK(!r.on());
}

static void testEStopLateFramesOnlyMakeUnsafe() {
    EStopRig r;
    r.start();
    CHECK(r.on());
    // An authentic "pressed" answering a poll from long ago: late, but
    // it counts at once.
    // (It uses the pendant's next seq, as a delayed frame of its own
    // would; the pendant's real frame with that seq is then a repeat.)
    Packet p = r.forge(r.pendantKey, 0, kSession, r.now - 500, 7, r.tx.responder().framesSent());
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::Late);
    CHECK(!r.on());
    r.steps(25);                             // fresh "not pressed" answers again
    r.pressReset();
    CHECK(r.on());
    // An authentic "not pressed" that is late changes nothing for the
    // better: after a press, it can't undo it.
    r.press();
    r.steps(2);
    CHECK(!r.on());
    r.release();
    p = r.forge(r.pendantKey, WirelessEStopTransmitter::kKnownFlags, kSession, r.now - 500, 7, 100000);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::Late);
    CHECK(r.rx.peer().flags() == 0);
    // A poll time we haven't reached yet is not fresh either.
    p = r.forge(r.pendantKey, WirelessEStopTransmitter::kKnownFlags, kSession, r.now + 5, 7, 100001);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::Late);
}

static void testEStopForgedAndReplayed() {
    EStopRig r;
    r.start();
    const Packet oldGood = r.up.recorded.back();   // a "not pressed" answer
    r.press();
    r.steps(2);
    CHECK(!r.on());
    // Played back: stale (and late).
    CHECK(r.rx.onPacket(oldGood.data(), oldGood.size(), r.now) == Peer::Result::Stale);
    // The latest frame sent again: a repeat, also stale.
    const Packet latest = r.up.recorded.back();
    CHECK(r.rx.onPacket(latest.data(), latest.size(), r.now) == Peer::Result::Stale);
    // Forged with the wrong key, every field right.
    AesCmacSafetyMac wrong(kKeyB);
    Packet p = r.forge(wrong, WirelessEStopTransmitter::kKnownFlags, kSession, r.now - 1, 7, 50000);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::BadMac);
    p = r.forge(wrong, WirelessEStopTransmitter::kKnownFlags, kSession, r.now - 1, 8, 0);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::BadMac);
    r.pressReset();
    CHECK(!r.on());
    // Another device's frame is not ours.
    wsafe::Frame f;
    f.deviceId = 0x12345678;
    Packet q(wsafe::kFrameLen);
    wsafe::encode(f, r.pendantKey, q.data());
    CHECK(r.rx.onPacket(q.data(), q.size(), r.now) == Peer::Result::NotForUs);
    // Authentic, but a flag this receiver doesn't know, or a poll
    // looped back: trust drops.
    r.release();
    r.steps(25);
    r.pressReset();
    CHECK(r.on());
    p = r.forge(r.pendantKey, 0x07, kSession, r.now - 1, 7, 60000);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::BadFrame);
    CHECK(!r.on());
    r.steps(25);
    r.pressReset();
    CHECK(r.on());
    p = r.forge(r.pendantKey, 0, kSession, r.now - 1, 7, 0, wsafe::Kind::Poll);
    CHECK(r.rx.onPacket(p.data(), p.size(), r.now) == Peer::Result::BadFrame);
    CHECK(!r.on());
}

static void testEStopForgedPolls() {
    EStopRig r;
    r.start();
    const unsigned heard = r.tx.responder().pollsHeard();
    // A poll with a time in the future, made without the key: refused,
    // so nobody can collect answers to play back later.
    AesCmacSafetyMac wrong(kKeyB);
    Packet p = r.forge(wrong, 0, kSession, r.now + 1000, 0, 0, wsafe::Kind::Poll);
    CHECK(r.tx.onPacket(p.data(), p.size(), r.now) == Responder::PollResult::BadMac);
    // An old poll played back: ignored, the pendant keeps echoing the newest.
    const Packet oldPoll = r.down.recorded[r.down.recorded.size() - 2];
    CHECK(r.tx.onPacket(oldPoll.data(), oldPoll.size(), r.now) == Responder::PollResult::Old);
    CHECK(r.tx.responder().pollsHeard() == heard);
    // A status frame isn't a poll; session 0 isn't a session.
    p = r.forge(r.pendantKey, 3, kSession, r.now, 1, 1);
    CHECK(r.tx.onPacket(p.data(), p.size(), r.now) == Responder::PollResult::BadFrame);
    p = r.forge(r.pendantKey, 0, 0, r.now, 0, 0, wsafe::Kind::Poll);
    CHECK(r.tx.onPacket(p.data(), p.size(), r.now) == Responder::PollResult::BadFrame);
    r.steps(50);
    CHECK(r.on());
    CHECK(r.tx.responder().heardPollWithin(r.now, 10));
    r.down.on = false;
    r.steps(40);
    CHECK(!r.tx.responder().heardPollWithin(r.now, 20));   // the pendant can show it
}

static void testControllerRestart() {
    // Before: a running controller, everything recorded.
    EStopRig r;
    r.start();
    r.steps(100);
    CHECK(r.on());
    std::vector<Packet> recorded = r.up.recorded;   // "not pressed", old session

    // The controller restarts with a new session; the pendant is jammed
    // and the recordings are played to the new controller.
    EStopRig n(0, 7, 0x5E55A002);
    n.up.on = false;
    for (int i = 0; i < 100; ++i) {
        if (i < static_cast<int>(recorded.size())) {
            const Packet& p = recorded[i];
            const Peer::Result res = n.rx.onPacket(p.data(), p.size(), n.now);
            // Late, or dropped unchecked: one a tick is over the budget.
            CHECK(res == Peer::Result::Late || res == Peer::Result::Stale ||
                  res == Peer::Result::RateLimited);
        }
        n.step();
        if (i % 10 == 0) n.pressReset();
    }
    CHECK(!n.on());                          // the gap the one-way version had is closed
    CHECK(!n.rx.peer().trusted());

    // An old session's "pressed" still counts.
    EStopRig m;
    m.start();
    Packet p = m.forge(m.pendantKey, 0, 0x0BAD5E55, 0, 7, 9999);
    CHECK(m.rx.onPacket(p.data(), p.size(), m.now) == Peer::Result::Late);
    CHECK(!m.on());

    // The pendant follows the new controller's session by itself.
    EStopRig q;
    q.start();
    CHECK(q.on());
    Packet newPoll = q.forge(q.pendantKey, 0, 0x5E55A003, 5, 0, 0, wsafe::Kind::Poll);
    CHECK(q.tx.onPacket(newPoll.data(), newPoll.size(), q.now) == Responder::PollResult::Accepted);

    // Session 0 on the controller: never safe.
    EStopRig z(0, 7, 0);
    z.steps(100);
    z.pressReset();
    CHECK(!z.on());
    // Even a frame claiming session 0 (the pendant refuses such polls,
    // so only other firmware or a forger with the key would send it)
    // is late, never fresh.
    Packet zp = z.forge(z.pendantKey, WirelessEStopTransmitter::kKnownFlags, 0, z.now, 7, 50000);
    CHECK(z.rx.onPacket(zp.data(), zp.size(), z.now) == Peer::Result::Late);
}

static void testEStopTransmitterRestart() {
    EStopRig r;
    r.start();
    CHECK(r.on());
    // The pendant restarts quickly with its next boot number: its seq
    // starts again at 0, taken as a restart, and trust is earned again.
    WirelessEStopTransmitter again(r.padLink, r.nc1, r.nc2, kPendant, 8, r.pendantKey, respCfg());
    for (int i = 0; i < 12; ++i) {
        r.down.deliver(r.now, [&](const Packet& p) { again.onPacket(p.data(), p.size(), r.now); });
        again.poll(r.now);
        r.deliverUp();
        r.rx.poll(r.now);
        ++r.now;
    }
    CHECK(r.rx.peer().stats().restarts == 1);
    CHECK(!r.on());
    r.pressReset();
    CHECK(!r.on());                          // one fresh answer since the restart
    for (int i = 0; i < 10; ++i) {
        r.down.deliver(r.now, [&](const Packet& p) { again.onPacket(p.data(), p.size(), r.now); });
        again.poll(r.now);
        r.deliverUp();
        r.rx.poll(r.now);
        ++r.now;
    }
    r.pressReset();
    CHECK(r.on());
    // Frames from the old boot are now stale.
    r.tx.onPacket(r.down.recorded.back().data(), wsafe::kFrameLen, r.now);
    r.tx.poll(r.now);
    r.up.deliver(r.now + 5, [&](const Packet& p) { r.results.push_back(r.rx.onPacket(p.data(), p.size(), r.now)); });
    CHECK(r.results.back() == Peer::Result::Stale);
}

static void testEStopLinkRefuses() {
    EStopRig r;
    r.start();
    r.padLink.refuse = true;                 // the pendant's link is busy
    r.press();
    r.step();
    r.steps(2);
    CHECK(r.on());                           // not sent: the controller can't know yet
    r.padLink.refuse = false;
    r.steps(2);                              // sent on the next poll()
    CHECK(!r.on());
    // The controller's link refusing polls: tried every tick, counted,
    // and without polls there are no fresh answers.
    EStopRig c;
    c.start();
    c.ctlLink.refuse = true;
    c.steps(40);
    CHECK(c.rx.peer().stats().pollsNotSent >= 30);
    CHECK(!c.on());
}

static void testEStopChatterAndFlood() {
    EStopRig r;
    r.start();
    // A contact chattering every tick: an unsafe change at most every
    // eventGapTicks, plus the answers to polls.
    const unsigned before = r.up.sent;
    for (int i = 0; i < 100; ++i) {
        if (i % 2) r.release(); else r.press();
        r.step();
    }
    CHECK(r.up.sent - before <= 100 / 3 + 10 + 1);
    CHECK(!r.on());

    // Someone floods frames with the pendant's id: past the budget they
    // are dropped before the MAC is computed.
    EStopRig f;
    f.start();
    AesCmacSafetyMac wrong(kKeyB);
    const unsigned macsBefore = f.controllerKey.calls;
    unsigned limited = 0;
    for (int i = 0; i < 200; ++i) {
        Packet p = f.forge(wrong, 3, kSession, f.now, 7, 70000 + i);
        if (f.rx.onPacket(p.data(), p.size(), f.now) == Peer::Result::RateLimited) ++limited;
    }
    CHECK(limited >= 190);
    CHECK(f.controllerKey.calls - macsBefore <= 8);
    CHECK(f.rx.peer().stats().rateLimited == limited);
    // A flood that never stops ends in a timeout: unsafe, not "safe on
    // stale data".
    for (int t = 0; t < 60; ++t) {
        for (int i = 0; i < 20; ++i) {
            Packet p = f.forge(wrong, 3, kSession, f.now, 7, 80000 + t * 20 + i);
            f.rx.onPacket(p.data(), p.size(), f.now);
        }
        f.step();
    }
    CHECK(!f.on());
}

// ---- lockout/tagout ----

struct LockPoint {
    TestSwitch s1, s2;
    AesCmacSafetyMac key;
    WirelessLockTransmitter tx;
    LockPoint(wsafe::iSafetyLink& link, uint32_t id, const uint8_t k[16], uint16_t boot = 1)
        : key(k), tx(link, s1, s2, id, boot, key, respCfg()) {}
    void apply(uint32_t holder) { tx.setHolder(holder); s1.set(false); s2.set(false); }
    void remove() { tx.setHolder(0); s1.set(true); s2.set(true); }
};

static const uint32_t kPointA = 0x10C0000A, kPointB = 0x10C0000B;

struct LotoRig {
    uint32_t now = 0;
    Wire downA, downB, up;
    WireLink upLink;
    // The controller's link sends to each point's own wire.
    struct CtlLink : wsafe::iSafetyLink {
        LotoRig* r = nullptr;
        unsigned flushes = 0;
        bool send(uint32_t id, const uint8_t* f, size_t n) override {
            (id == kPointA ? r->downA : r->downB).send(f, n, r->now);
            return true;
        }
        void flush() override { ++flushes; }
    } ctlLink;
    LockPoint a, b;
    AesCmacSafetyMac keyA{kKeyA}, keyB{kKeyB};
    LockoutTagout loto;
    int changes = 0;
    std::vector<size_t> changed;

    explicit LotoRig(uint32_t session = kSession)
        : a(upLink, kPointA, kKeyA), b(upLink, kPointB, kKeyB), loto(ctlLink, session, peerCfg()) {
        upLink.wire = &up; upLink.now = &now;
        ctlLink.r = this;
        loto.setChangeCallback(&LotoRig::onChange, this);
    }
    static void onChange(LockoutTagout&, size_t i, void* ctx) {
        LotoRig* r = static_cast<LotoRig*>(ctx);
        ++r->changes;
        r->changed.push_back(i);
    }
    void addBoth() {
        CHECK(loto.addPoint("Press 3 main disconnect", kPointA, keyA));
        CHECK(loto.addPoint("Press 3 air supply", kPointB, keyB));
    }
    void step(LockoutTagout& l) {
        downA.deliver(now, [&](const Packet& p) { a.tx.onPacket(p.data(), p.size(), now); });
        downB.deliver(now, [&](const Packet& p) { b.tx.onPacket(p.data(), p.size(), now); });
        a.tx.poll(now);
        b.tx.poll(now);
        up.deliver(now, [&](const Packet& p) { l.onPacket(p.data(), p.size(), now); });
        l.poll(now);
        ++now;
    }
    void step() { step(loto); }
    void steps(int n) { while (n-- > 0) step(); }
    bool safe() const { return SafeInterlock::isFullySafe(loto); }
};

static void testLotoRegistration() {
    LotoRig r;
    CHECK(!r.safe());
    CHECK(!r.loto.reset());                                    // nothing registered: unsafe
    CHECK(!r.loto.addPoint("", 1, r.keyA));                    // a name is required
    CHECK(!r.loto.addPoint(nullptr, 1, r.keyA));
    r.addBoth();
    CHECK(!r.loto.addPoint("again", kPointA, r.keyA));         // same id twice
    CHECK(r.loto.pointCount() == 2);
    CHECK(std::strcmp(r.loto.pointName(1), "Press 3 air supply") == 0);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Unknown);
    r.step();
    CHECK(r.loto.pointPeer(0)->stats().pollsSent == 1 && r.loto.pointPeer(1)->stats().pollsSent == 1);

    LockoutTagout full(r.ctlLink, kSession);
    char names[LockoutTagout::kMaxPoints + 1][8];
    for (size_t i = 0; i <= LockoutTagout::kMaxPoints; ++i) {
        std::snprintf(names[i], sizeof names[i], "p%u", static_cast<unsigned>(i));
        const bool ok = full.addPoint(names[i], 100 + i, r.keyA);
        CHECK(ok == (i < LockoutTagout::kMaxPoints));
    }
    CHECK(!r.loto.removePoint(0x999));
}

static void testLotoApplyAndRelease() {
    LotoRig r;
    r.addBoth();
    r.steps(3);
    CHECK(!r.loto.reset());                                    // one answer each: not yet
    r.steps(10);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Released);
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Released);
    CHECK(!r.safe());                                          // latched at boot
    CHECK(r.loto.reset());
    CHECK(r.safe());

    // A worker locks out point A: sent at once.
    r.changes = 0; r.changed.clear();
    r.steps(4);
    r.a.apply(4242);
    r.steps(2);
    CHECK(!r.safe());
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(r.loto.pointHolder(0) == 4242);
    CHECK(r.changes == 1 && r.changed[0] == 0);
    CHECK(!r.loto.reset());

    // Point A goes quiet (battery, out of range): the lock is still on,
    // and the controller still says so.
    r.downA.on = false;
    r.steps(100);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(r.loto.pointHolder(0) == 4242);
    CHECK(r.loto.pointSilent(0));
    CHECK(!r.loto.reset());
    // A forged "released" with another key is ignored.
    AesCmacSafetyMac wrong(kKeyC);
    wsafe::Frame f;
    f.kind = wsafe::Kind::Lock;
    f.flags = WirelessLockTransmitter::kKnownFlags;
    f.deviceId = kPointA;
    f.session = kSession;
    f.boot = 1;
    uint8_t buf[wsafe::kFrameLen];
    for (int i = 0; i < 3; ++i) {
        f.time = r.now - 1;
        f.seq = 100000 + i;
        wsafe::encode(f, wrong, buf);
        CHECK(r.loto.onPacket(buf, sizeof buf, r.now) == Peer::Result::BadMac);
    }
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);

    // The worker takes the lock off; A is heard again.
    r.a.remove();
    r.downA.on = true;
    r.steps(25);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Released);
    CHECK(r.loto.pointHolder(0) == 0);
    CHECK(!r.safe());                                          // no restart by itself
    CHECK(r.loto.reset());
    CHECK(r.safe());
}

static void testLotoTwoWorkers() {
    LotoRig r;
    r.addBoth();
    r.steps(25);
    r.loto.reset();
    r.a.apply(1);
    r.b.apply(2);
    r.steps(2);
    CHECK(r.loto.pointHolder(0) == 1 && r.loto.pointHolder(1) == 2);
    r.a.remove();                                              // the first is done
    r.steps(25);
    CHECK(!r.loto.reset());                                    // the second isn't
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Applied);
    r.b.remove();
    r.steps(25);
    CHECK(r.loto.reset());
}

static void testLotoSilentWhileReleased() {
    LotoRig r;
    r.addBoth();
    r.steps(25);
    r.loto.reset();
    CHECK(r.safe());
    r.downB.on = false;                                        // B can't be polled (last at 20)
    r.steps(25);
    CHECK(r.safe());                                           // within the timeout
    r.steps(10);
    CHECK(!r.safe());                                          // a lock might be on it now
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Unknown);
    CHECK(!r.loto.reset());
    // B is dead; a supervisor takes it out of the controller.
    CHECK(r.loto.removePoint(kPointB));
    CHECK(r.loto.pointCount() == 1);
    CHECK(!r.safe());                                          // still latched
    CHECK(r.loto.reset());
    CHECK(r.safe());
    // B's frames are now not ours.
    const Packet bFrame = r.up.recorded.back();
    wsafe::Frame f;
    CHECK(wsafe::decode(bFrame.data(), bFrame.size(), f));
    if (f.deviceId == kPointB) {
        CHECK(r.loto.onPacket(bFrame.data(), bFrame.size(), r.now) == Peer::Result::NotForUs);
    }
    // Removing the last point leaves it watching nothing: unsafe.
    CHECK(r.loto.removePoint(kPointA));
    CHECK(!r.safe());
    CHECK(!r.loto.reset());
}

static void testLotoSwitchesDisagree() {
    LotoRig r;
    r.addBoth();
    r.steps(25);
    r.loto.reset();
    r.a.s2.set(false);                                         // only one switch sees a lock
    r.steps(2);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(!r.safe());
    CHECK(!r.loto.reset());
}

static void testLotoLateApplied() {
    LotoRig r;
    r.addBoth();
    r.steps(25);
    r.loto.reset();
    // The network holds A's frames back; while it does, A's lock goes on.
    r.up.holdFor = 60;
    r.a.apply(31);
    r.steps(100);
    CHECK(!r.safe());
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);   // from late frames
    CHECK(r.loto.pointHolder(0) == 31);
    CHECK(r.loto.pointPeer(0)->stats().late > 0);
}

static void testLotoControllerRestart() {
    LotoRig r;
    r.addBoth();
    r.steps(25);
    r.a.apply(77);
    r.steps(5);
    // The controller restarts (new session): a new LockoutTagout learns
    // A's lock from the points themselves.
    LotoRig::CtlLink link2;
    link2.r = &r;
    LockoutTagout fresh(link2, 0x5E55A002, peerCfg());
    CHECK(fresh.addPoint("A", kPointA, r.keyA));
    CHECK(fresh.addPoint("B", kPointB, r.keyB));
    CHECK(fresh.pointState(0) == LockoutTagout::PointState::Unknown);
    r.downA.clear(); r.downB.clear(); r.up.clear();
    for (int i = 0; i < 25; ++i) r.step(fresh);
    CHECK(fresh.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(fresh.pointHolder(0) == 77);
    CHECK(fresh.pointState(1) == LockoutTagout::PointState::Released);
    CHECK(!fresh.reset());
    r.a.remove();
    for (int i = 0; i < 25; ++i) r.step(fresh);
    CHECK(fresh.reset());
}

// ---- a gateway ----

// Two devices (an e-stop pendant and a lockout point) behind one
// gateway, say on CAN FD; the controller on Ethernet. The controller's
// polls for both go in one datagram, the gateway hands each frame on
// unchanged, and bundles the answers into one datagram back.
static void testGateway() {
    uint32_t now = 0;
    Wire ctlToGw, gwToCtl, gwToPad, gwToLock, padToGw, lockToGw;

    struct CtlLink : wsafe::iSafetyLink {      // everything goes to the gateway
        Wire* w = nullptr; uint32_t* now = nullptr;
        wsafe::FrameBundle<4> bundle;
        unsigned datagrams = 0;
        bool send(uint32_t, const uint8_t* f, size_t) override { return bundle.add(f); }
        void flush() override {
            if (bundle.count() == 0) return;
            w->send(bundle.data(), bundle.size(), *now);
            ++datagrams;
            bundle.clear();
        }
    } ctl;
    ctl.w = &ctlToGw; ctl.now = &now;
    WireLink padUp, lockUp;
    padUp.wire = &padToGw; padUp.now = &now;
    lockUp.wire = &lockToGw; lockUp.now = &now;

    AesCmacSafetyMac padKey(kKeyA), lockKey(kKeyB), padKeyCtl(kKeyA), lockKeyCtl(kKeyB);
    TestSwitch nc1, nc2, sw1, sw2, resetButton(false);
    WirelessEStopTransmitter pad(padUp, nc1, nc2, kPendant, 3, padKey, respCfg());
    WirelessLockTransmitter  lock(lockUp, sw1, sw2, kPointA, 9, lockKey, respCfg());

    // The controller: an e-stop and a LOTO, polled together.
    WirelessEStopReceiver rx(ctl, kPendant, padKeyCtl, kSession, peerCfg());
    LockoutTagout         loto(ctl, kSession, peerCfg());
    CHECK(loto.addPoint("Cell 2 disconnect", kPointA, lockKeyCtl));
    TestOutput out;
    EStop estop(rx.channel1(), rx.channel2(), out, &resetButton);
    SafeZone zone;
    zone.addMember(estop, "Cell 2 pendant", 2001);
    zone.addMember(loto, "Cell 2 LOTO", 2002);

    std::vector<Packet> forwardedDown, forwardedUp;   // what the gateway passed on
    unsigned upDatagrams = 0, downDatagrams = 0, peerResults = 0;
    wsafe::FrameBundle<4> upBundle;
    auto step = [&]() {
        // Gateway: datagrams from the controller, split and passed on.
        ctlToGw.deliver(now, [&](const Packet& d) {
            ++downDatagrams;
            wsafe::forEachFrame(d.data(), d.size(), [&](const uint8_t* fr) {
                wsafe::Frame f;
                if (!wsafe::decode(fr, wsafe::kFrameLen, f)) return;
                forwardedDown.push_back(Packet(fr, fr + wsafe::kFrameLen));
                (f.deviceId == kPendant ? gwToPad : gwToLock).send(fr, wsafe::kFrameLen, now);
            });
        });
        gwToPad.deliver(now, [&](const Packet& p) { pad.onPacket(p.data(), p.size(), now); });
        gwToLock.deliver(now, [&](const Packet& p) { lock.onPacket(p.data(), p.size(), now); });
        pad.poll(now);
        lock.poll(now);
        // Gateway: device frames collected, one datagram a tick.
        auto collect = [&](const Packet& p) { forwardedUp.push_back(p); upBundle.add(p.data()); };
        padToGw.deliver(now, collect);
        lockToGw.deliver(now, collect);
        if (upBundle.count()) {
            gwToCtl.send(upBundle.data(), upBundle.size(), now);
            ++upDatagrams;
            upBundle.clear();
        }
        // Controller.
        gwToCtl.deliver(now, [&](const Packet& d) {
            wsafe::forEachFrame(d.data(), d.size(), [&](const uint8_t* fr) {
                // Each owner takes its own device's frames.
                if (rx.onPacket(fr, wsafe::kFrameLen, now) != Peer::Result::NotForUs) ++peerResults;
                if (loto.onPacket(fr, wsafe::kFrameLen, now) != Peer::Result::NotForUs) ++peerResults;
            });
        });
        rx.poll(now);
        loto.poll(now);
        ctl.flush();
        zone.EvaluateSafe();
        ++now;
    };
    for (int i = 0; i < 25; ++i) step();
    resetButton.set(true); resetButton.set(false);
    CHECK(loto.reset());
    zone.EvaluateSafe();
    CHECK(SafeInterlock::isFullySafe(zone));
    for (int i = 0; i < 200; ++i) step();
    CHECK(SafeInterlock::isFullySafe(zone));
    // One datagram each way a poll round, carrying both devices.
    CHECK(downDatagrams == ctl.datagrams);
    CHECK(downDatagrams == 23);                          // ticks 0..224, every 10
    CHECK(forwardedDown.size() == 2 * downDatagrams);
    CHECK(upDatagrams <= downDatagrams + 1);
    CHECK(peerResults == forwardedUp.size());
    // The gateway changed nothing: what it forwarded is what was sent.
    bool same = true;
    for (size_t i = 0; i < forwardedUp.size(); ++i) {
        const Packet& p = forwardedUp[i];
        const std::vector<Packet>& src = (p[4] == (kPendant & 0xFF)) ? padToGw.recorded : lockToGw.recorded;
        bool found = false;
        for (const Packet& s : src) found = found || s == p;
        same = same && found;
    }
    CHECK(same);
    // A press behind the gateway still goes at once.
    nc1.set(false); nc2.set(false);
    step(); step(); step();                              // pendant -> gateway -> controller
    CHECK(!SafeInterlock::isFullySafe(zone));
    CHECK(!out.on);
    // The gateway losing power: everything behind it times out.
    nc1.set(true); nc2.set(true);
    for (int i = 0; i < 30; ++i) step();
    resetButton.set(true); resetButton.set(false);
    zone.EvaluateSafe();
    CHECK(SafeInterlock::isFullySafe(zone));
    ctlToGw.on = false;
    gwToCtl.on = false;
    for (int i = 0; i < 40; ++i) step();
    CHECK(!SafeInterlock::isFullySafe(zone));
    CHECK(loto.pointState(0) == LockoutTagout::PointState::Unknown);
}

int main() {
    testAesCmacSafetyMac();
    testFrameLayout();
    testBundles();
    testEStopBootAndReset();
    testEStopPressIsImmediate();
    testEStopPressLost();
    testEStopOneContactWelded();
    testEStopSilence(0);
    testEStopSilence(0xFFFFFFF0u);   // the tick counter wraps mid-test
    testEStopLossTolerated();
    testEStopDelayedFramesAreLate();
    testEStopLateFramesOnlyMakeUnsafe();
    testEStopForgedAndReplayed();
    testEStopForgedPolls();
    testControllerRestart();
    testEStopTransmitterRestart();
    testEStopLinkRefuses();
    testEStopChatterAndFlood();
    testLotoRegistration();
    testLotoApplyAndRelease();
    testLotoTwoWorkers();
    testLotoSilentWhileReleased();
    testLotoSwitchesDisagree();
    testLotoLateApplied();
    testLotoControllerRestart();
    testGateway();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
