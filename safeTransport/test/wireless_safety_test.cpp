// Host test for the wireless e-stop and lockout/tagout: the frame and
// its MAC, WirelessEStopTransmitter/Receiver driving an EStop, and
// WirelessLockTransmitters watched by a LockoutTagout, over a
// simulated radio that can lose, block, record and forge packets.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I.. -I../../iTransport/itransport/inc -I../../iRadio/crypto/inc wireless_safety_test.cpp ../WirelessSafetyFrame.cpp ../EStop.cpp ../LockoutTagout.cpp ../SafeDevice.cpp ../SafeZone.cpp -o wireless_safety_test
#include <cstdio>
#include <cstring>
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

// ---- the simulated hardware ----

// One radio channel. Every write() is one packet, heard by the
// listener at the next deliver(). The radio may also be off (nothing
// arrives), lose every n-th packet, or refuse writes (busy).
class SimRadio : public iTransport {
public:
    bool     on = true;
    bool     busy = false;
    unsigned loseEvery = 0;        // 0: none; n: lose every n-th packet
    std::vector<Packet> air;       // sent, not yet delivered
    std::vector<Packet> recorded;  // everything ever sent, for replays
    unsigned sent = 0;

    bool write(const uint8_t* data, size_t len) override {
        if (busy) return false;
        Packet p(data, data + len);
        recorded.push_back(p);
        ++sent;
        if (on && !(loseEvery && sent % loseEvery == 0)) air.push_back(p);
        return true;
    }
    void setRxSink(iTransportRxSink&) override {}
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
    f.boot = 0x5566;
    f.seq = 0x778899AA;
    f.holderId = 0xBBCCDDEE;
    uint8_t buf[wsafe::kFrameLen];
    wsafe::encode(f, mac, buf);
    const uint8_t body[18] = {1, 2, 0x02, 0, 0x44, 0x33, 0x22, 0x11, 0x66, 0x55,
                              0xAA, 0x99, 0x88, 0x77, 0xEE, 0xDD, 0xCC, 0xBB};
    CHECK(std::memcmp(buf, body, 18) == 0);   // little-endian, as documented
    CHECK(wsafe::verify(buf, sizeof buf, mac));

    wsafe::Frame g;
    CHECK(wsafe::decode(buf, sizeof buf, g));
    CHECK(g.kind == f.kind && g.flags == f.flags && g.deviceId == f.deviceId);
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
    buf[0] = 2;
    CHECK(!wsafe::decode(buf, sizeof buf, g));        // another version
}

// ---- the e-stop ----

struct EStopRig {
    SimRadio radio;
    AesCmacSafetyMac pendantKey{kKeyA};
    AesCmacSafetyMac machineKey{kKeyA};
    TestSwitch nc1, nc2, resetButton{false};
    wsafe::Sender::Config txCfg;
    wsafe::Peer::Config   rxCfg;
    WirelessEStopTransmitter tx;
    WirelessEStopReceiver    rx;
    TestOutput out;
    EStop      estop;
    uint32_t   now;
    std::vector<wsafe::Peer::Result> results;

    static wsafe::Sender::Config txc() { wsafe::Sender::Config c; c.periodTicks = 10; return c; }
    static wsafe::Peer::Config rxc() { wsafe::Peer::Config c; c.timeoutTicks = 35; c.framesToTrust = 2; return c; }

    explicit EStopRig(uint32_t start = 0, uint16_t boot = 7)
        : tx(radio, nc1, nc2, 0xE5700001, boot, pendantKey, txc()),
          rx(0xE5700001, machineKey, rxc()),
          estop(rx.channel1(), rx.channel2(), out, &resetButton), now(start) {}

    void deliver() {
        std::vector<Packet> air;
        air.swap(radio.air);
        for (const Packet& p : air) results.push_back(rx.onPacket(p.data(), p.size(), now));
    }
    void step() {
        tx.poll(now);
        deliver();
        rx.poll(now);
        ++now;
    }
    void steps(int n) { while (n-- > 0) step(); }
    void pressReset() { resetButton.set(true); resetButton.set(false); }
    bool safe() const { return SafeInterlock::isFullySafe(estop); }
};

static void testEStopBootAndReset() {
    EStopRig r;
    CHECK(!r.out.on && r.out.writes == 1);   // driven off at construction
    r.step();                                // first frame: not trusted yet
    CHECK(!r.rx.linkTrusted());
    CHECK(!r.rx.channel1().GetSafe1State());
    r.pressReset();
    CHECK(!r.safe());                        // reset refused: not heard enough
    r.steps(10);                             // second frame
    CHECK(r.rx.linkTrusted());
    CHECK(r.rx.channel1().GetSafe1State() && r.rx.channel2().GetSafe1State());
    CHECK(!r.safe() && !r.out.on);           // boot is latched
    r.pressReset();
    CHECK(r.safe() && r.out.on);
    r.steps(500);
    CHECK(r.safe() && r.out.on);
    CHECK(r.rx.stats().timeouts == 0 && r.rx.stats().lost == 0 && r.rx.stats().badMacs == 0);
    CHECK(r.tx.framesSent() == 52);          // one every 10 ticks, ticks 0-510
}

static void testEStopPress() {
    EStopRig r;
    r.steps(20);
    r.pressReset();
    CHECK(r.out.on);
    r.steps(3);                               // mid-period
    const unsigned sentBefore = r.radio.sent;
    r.nc1.set(false); r.nc2.set(false);       // pressed: both contacts open
    r.step();
    CHECK(r.radio.sent == sentBefore + 1);    // sent at once, not at the next period
    CHECK(!r.safe() && !r.out.on);
    r.nc1.set(true); r.nc2.set(true);         // pulled back out
    r.steps(30);
    CHECK(!r.out.on);                         // no restart by itself
    r.pressReset();
    CHECK(r.out.on);
}

static void testEStopOneContactWelded() {
    EStopRig r;
    r.steps(20);
    r.pressReset();
    r.nc2.set(false);                         // only one contact opens
    r.step();
    CHECK(!r.out.on);
    CHECK(r.rx.channel1().GetSafe1State() && !r.rx.channel2().GetSafe1State());
    CHECK(SafeInterlock::evaluate(r.estop) == SafeInterlock::Result::Unsafe);
    r.pressReset();
    CHECK(!r.out.on);                         // can't reset while they disagree
}

static void testEStopSilence(uint32_t start) {
    EStopRig r(start);
    r.steps(20);
    r.pressReset();
    CHECK(r.out.on);
    r.radio.on = false;                       // out of range / jammed
    // The last good frame was at most 9 ticks ago; still safe for a while.
    r.steps(20);
    CHECK(r.out.on);
    r.steps(30);
    CHECK(!r.out.on);                          // silent > 35 ticks
    CHECK(!r.rx.channel1().GetSafe1State() && !r.rx.channel2().GetSafe1State());
    CHECK(r.rx.stats().timeouts == 1);
    r.radio.on = true;
    r.steps(1);
    r.pressReset();
    CHECK(!r.out.on);                          // one frame since silence: not yet
    r.steps(10);
    r.pressReset();
    CHECK(r.out.on);
}

static void testEStopLossTolerated() {
    EStopRig r;
    r.radio.loseEvery = 2;                    // every other frame lost
    r.steps(40);
    r.pressReset();
    CHECK(r.out.on);
    r.steps(1000);
    CHECK(r.out.on);
    CHECK(r.rx.stats().lost >= 49);
    CHECK(r.rx.stats().timeouts == 0);
}

static void testEStopForgedAndReplayed() {
    EStopRig r;
    r.steps(20);
    r.pressReset();
    // Record a "not pressed" frame, then press.
    const Packet oldGood = r.radio.recorded.back();
    r.nc1.set(false); r.nc2.set(false);
    r.step();
    CHECK(!r.out.on);
    // Replay the old one: stale.
    CHECK(r.rx.onPacket(oldGood.data(), oldGood.size(), r.now) == wsafe::Peer::Result::Stale);
    // The latest frame ("pressed") sent again: a repeat, also stale.
    const Packet latest = r.radio.recorded.back();
    CHECK(r.rx.onPacket(latest.data(), latest.size(), r.now) == wsafe::Peer::Result::Stale);
    CHECK(r.rx.stats().stale == 2);
    // Forge a newer "not pressed" one with the wrong key.
    AesCmacSafetyMac wrong(kKeyB);
    wsafe::Frame f;
    f.kind = wsafe::Kind::EStop;
    f.flags = WirelessEStopTransmitter::kKnownFlags;
    f.deviceId = 0xE5700001;
    f.boot = 7;
    f.seq = 1000;
    uint8_t buf[wsafe::kFrameLen];
    wsafe::encode(f, wrong, buf);
    CHECK(r.rx.onPacket(buf, sizeof buf, r.now) == wsafe::Peer::Result::BadMac);
    // A new boot number, also forged.
    f.boot = 8;
    wsafe::encode(f, wrong, buf);
    CHECK(r.rx.onPacket(buf, sizeof buf, r.now) == wsafe::Peer::Result::BadMac);
    r.pressReset();
    CHECK(!r.out.on);
    CHECK(!r.rx.channel1().GetSafe1State());
    // Another device's frame is not ours.
    f.deviceId = 0x12345678;
    wsafe::encode(f, r.pendantKey, buf);
    CHECK(r.rx.onPacket(buf, sizeof buf, r.now) == wsafe::Peer::Result::NotForUs);
    // Authentic, but with a flag this receiver doesn't know: trust drops.
    r.nc1.set(true); r.nc2.set(true);
    r.steps(20);
    r.pressReset();
    CHECK(r.out.on);
    f.deviceId = 0xE5700001;
    f.boot = 7;
    f.seq = 5000;
    f.flags = 0x07;
    wsafe::encode(f, r.pendantKey, buf);
    CHECK(r.rx.onPacket(buf, sizeof buf, r.now) == wsafe::Peer::Result::BadFrame);
    CHECK(!r.out.on);
}

static void testEStopTransmitterRestart() {
    EStopRig r;
    r.steps(20);
    r.pressReset();
    CHECK(r.out.on);
    // The pendant restarts quickly (inside the timeout) with its next
    // boot number: its seq starts again at 0, which is accepted as a
    // restart, and trust has to be earned again.
    WirelessEStopTransmitter again(r.radio, r.nc1, r.nc2, 0xE5700001, 8, r.pendantKey, EStopRig::txc());
    again.poll(r.now);
    r.deliver();
    CHECK(r.results.back() == wsafe::Peer::Result::Restarted);
    CHECK(!r.out.on);
    CHECK(r.rx.stats().restarts == 1);
    // A frame from the old boot is now stale.
    r.tx.poll(r.now + 100);
    r.deliver();
    CHECK(r.results.back() == wsafe::Peer::Result::Stale);
    for (int i = 0; i < 11; ++i) { again.poll(r.now); r.deliver(); r.rx.poll(r.now); ++r.now; }
    r.pressReset();
    CHECK(r.out.on);
    // A restart with an OLD boot number (its flash was not updated) is
    // refused; the pendant then goes unheard and the machine stops.
    WirelessEStopTransmitter bad(r.radio, r.nc1, r.nc2, 0xE5700001, 7, r.pendantKey, EStopRig::txc());
    for (int i = 0; i < 50; ++i) { bad.poll(r.now); r.deliver(); r.rx.poll(r.now); ++r.now; }
    CHECK(r.results.back() == wsafe::Peer::Result::Stale);
    CHECK(!r.out.on);
}

static void testEStopRadioBusy() {
    EStopRig r;
    r.steps(20);
    r.pressReset();
    r.radio.busy = true;
    r.nc1.set(false); r.nc2.set(false);
    r.step();
    CHECK(r.out.on);                          // not sent yet: the machine can't know
    r.radio.busy = false;
    r.step();                                 // the change is sent on the next poll
    CHECK(!r.out.on);
}

// ---- lockout/tagout ----

struct LockPoint {
    TestSwitch s1, s2;
    AesCmacSafetyMac key;
    WirelessLockTransmitter tx;
    LockPoint(SimRadio& radio, uint32_t id, const uint8_t k[16], uint16_t boot = 1)
        : key(k), tx(radio, s1, s2, id, boot, key, cfg()) {}
    static wsafe::Sender::Config cfg() { wsafe::Sender::Config c; c.periodTicks = 10; return c; }
    void apply(uint32_t holder) { tx.setHolder(holder); s1.set(false); s2.set(false); }
    void remove() { tx.setHolder(0); s1.set(true); s2.set(true); }
};

struct LotoRig {
    SimRadio radio;
    LockPoint a, b;
    AesCmacSafetyMac keyA{kKeyA}, keyB{kKeyB};
    LockoutTagout loto;
    uint32_t now = 0;
    bool aOn = true, bOn = true;   // whether each point's frames reach the air
    int changes = 0;
    std::vector<size_t> changed;

    static wsafe::Peer::Config cfg() { wsafe::Peer::Config c; c.timeoutTicks = 35; c.framesToTrust = 2; return c; }
    LotoRig() : a(radio, 0x10C0000A, kKeyA), b(radio, 0x10C0000B, kKeyB), loto(cfg()) {
        loto.setChangeCallback(&LotoRig::onChange, this);
    }
    static void onChange(LockoutTagout&, size_t i, void* ctx) {
        LotoRig* r = static_cast<LotoRig*>(ctx);
        ++r->changes;
        r->changed.push_back(i);
    }
    void addBoth() {
        CHECK(loto.addPoint("Press 3 main disconnect", 0x10C0000A, keyA));
        CHECK(loto.addPoint("Press 3 air supply", 0x10C0000B, keyB));
    }
    void deliver(LockoutTagout& l) {
        std::vector<Packet> air;
        air.swap(radio.air);
        for (const Packet& p : air) l.onPacket(p.data(), p.size(), now);
    }
    void step() {
        radio.on = aOn; a.tx.poll(now);
        radio.on = bOn; b.tx.poll(now);
        radio.on = true;
        deliver(loto);
        loto.poll(now);
        ++now;
    }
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
    CHECK(!r.loto.addPoint("again", 0x10C0000A, r.keyA));      // same id twice
    CHECK(r.loto.pointCount() == 2);
    CHECK(std::strcmp(r.loto.pointName(1), "Press 3 air supply") == 0);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Unknown);

    LockoutTagout full;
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
    r.steps(1);
    CHECK(!r.loto.reset());                                    // heard once: not yet
    r.steps(10);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Released);
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Released);
    CHECK(!r.safe());                                          // latched at boot
    CHECK(r.loto.reset());
    CHECK(r.safe());

    // A worker locks out point A.
    r.changes = 0; r.changed.clear();
    r.steps(4);
    r.a.apply(4242);
    r.step();                                                  // sent at once
    CHECK(!r.safe());
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(r.loto.pointHolder(0) == 4242);
    CHECK(r.changes == 1 && r.changed[0] == 0);
    CHECK(!r.loto.reset());

    // Point A's transmitter goes quiet (battery, out of range): the lock
    // is still on, and the controller still says so.
    r.aOn = false;
    r.steps(100);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(r.loto.pointHolder(0) == 4242);
    CHECK(r.loto.pointSilent(0));
    CHECK(!r.loto.reset());
    // A frame forged with another key saying "released" is ignored.
    AesCmacSafetyMac wrong(kKeyC);
    wsafe::Frame f;
    f.kind = wsafe::Kind::Lock;
    f.flags = WirelessLockTransmitter::kKnownFlags;
    f.deviceId = 0x10C0000A;
    f.boot = 1;
    f.seq = 100000;
    uint8_t buf[wsafe::kFrameLen];
    for (int i = 0; i < 3; ++i) {
        f.seq += 1;
        wsafe::encode(f, wrong, buf);
        CHECK(r.loto.onPacket(buf, sizeof buf, r.now) == wsafe::Peer::Result::BadMac);
    }
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);

    // The worker takes the lock off; A is heard again.
    r.a.remove();
    r.aOn = true;
    r.steps(11);
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Released);
    CHECK(r.loto.pointHolder(0) == 0);
    CHECK(!r.safe());                                          // no restart by itself
    CHECK(r.loto.reset());
    CHECK(r.safe());
}

static void testLotoTwoWorkers() {
    LotoRig r;
    r.addBoth();
    r.steps(20);
    r.loto.reset();
    r.a.apply(1);
    r.b.apply(2);
    r.steps(2);
    CHECK(r.loto.pointHolder(0) == 1 && r.loto.pointHolder(1) == 2);
    r.a.remove();                                              // the first is done
    r.steps(20);
    CHECK(!r.loto.reset());                                    // the second isn't
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Applied);
    r.b.remove();
    r.steps(20);
    CHECK(r.loto.reset());
}

static void testLotoSilentWhileReleased() {
    LotoRig r;
    r.addBoth();
    r.steps(20);
    r.loto.reset();
    CHECK(r.safe());
    r.bOn = false;                                             // B can't be heard (last at tick 10)
    r.steps(20);
    CHECK(r.safe());                                           // within the timeout
    r.steps(20);
    CHECK(!r.safe());                                          // a lock might be on it now
    CHECK(r.loto.pointState(1) == LockoutTagout::PointState::Unknown);
    CHECK(!r.loto.reset());
    // B is dead; a supervisor takes it out of the controller.
    CHECK(r.loto.removePoint(0x10C0000B));
    CHECK(r.loto.pointCount() == 1);
    CHECK(!r.safe());                                          // still latched
    CHECK(r.loto.reset());
    CHECK(r.safe());
    // B's frames are now not ours.
    r.bOn = true;
    r.radio.air.clear();
    r.b.tx.poll(r.now + 1000);
    CHECK(r.loto.onPacket(r.radio.air.back().data(), r.radio.air.back().size(), r.now) ==
          wsafe::Peer::Result::NotForUs);
    // Removing the last point leaves it watching nothing: unsafe.
    CHECK(r.loto.removePoint(0x10C0000A));
    CHECK(!r.safe());
    CHECK(!r.loto.reset());
}

static void testLotoSwitchesDisagree() {
    LotoRig r;
    r.addBoth();
    r.steps(20);
    r.loto.reset();
    r.a.s2.set(false);                                         // only one switch sees a lock
    r.step();
    CHECK(r.loto.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(!r.safe());
    CHECK(!r.loto.reset());
}

static void testLotoControllerRestart() {
    LotoRig r;
    r.addBoth();
    r.steps(20);
    r.a.apply(77);
    r.steps(5);
    // The controller restarts: a new LockoutTagout learns A's lock
    // from the air.
    LockoutTagout fresh(LotoRig::cfg());
    CHECK(fresh.addPoint("A", 0x10C0000A, r.keyA));
    CHECK(fresh.addPoint("B", 0x10C0000B, r.keyB));
    CHECK(fresh.pointState(0) == LockoutTagout::PointState::Unknown);
    for (int i = 0; i < 20; ++i) {
        r.a.tx.poll(r.now); r.b.tx.poll(r.now);
        r.deliver(fresh);
        fresh.poll(r.now);
        ++r.now;
    }
    CHECK(fresh.pointState(0) == LockoutTagout::PointState::Applied);
    CHECK(fresh.pointHolder(0) == 77);
    CHECK(fresh.pointState(1) == LockoutTagout::PointState::Released);
    CHECK(!fresh.reset());
}

static void testLotoInZone() {
    LotoRig r;
    r.addBoth();
    EStopRig e;
    SafeZone zone;
    zone.addMember(r.loto, "Press 3 LOTO", 3001);
    zone.addMember(e.estop, "Press 3 pendant", 3002);
    for (int i = 0; i < 20; ++i) { r.step(); e.step(); }
    r.loto.reset();
    e.pressReset();
    zone.EvaluateSafe();
    CHECK(SafeInterlock::isFullySafe(zone));
    r.a.apply(9);
    r.step();
    zone.EvaluateSafe();
    CHECK(!SafeInterlock::isFullySafe(zone));
    CHECK(e.out.on);                                           // the pendant itself is fine
}

int main() {
    testAesCmacSafetyMac();
    testFrameLayout();
    testEStopBootAndReset();
    testEStopPress();
    testEStopOneContactWelded();
    testEStopSilence(0);
    testEStopSilence(0xFFFFFFF0u);   // the tick counter wraps mid-test
    testEStopLossTolerated();
    testEStopForgedAndReplayed();
    testEStopTransmitterRestart();
    testEStopRadioBusy();
    testLotoRegistration();
    testLotoApplyAndRelease();
    testLotoTwoWorkers();
    testLotoSilentWhileReleased();
    testLotoSwitchesDisagree();
    testLotoControllerRestart();
    testLotoInZone();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
