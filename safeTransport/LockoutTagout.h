#pragma once
#include <cstddef>
#include <cstdint>
#include "Safe.h"
#include "WirelessSafetyFrame.h"

// Lockout/tagout watched over the air.
//
// What it is NOT: a replacement for the lock. Under OSHA 29 CFR
// 1910.147 (general knowledge, not checked here) a worker isolates the
// energy at an energy-isolating device and puts their own lock on it;
// a control circuit (a stop button, a PLC input, this class) is not an
// energy-isolating device. The physical lock is the protection. This
// class is the second line: it tells the controller which lockout
// points have a lock on them and by whom (the "tag"), keeps the
// machine's safety outputs off while any does, and stops a lock that
// has been applied from being forgotten by the controls.
//
// Each lockout point is a hasp or lock box with a transmitter
// (WirelessLockTransmitter): two switches that see a lock in place,
// and the id of whoever applied it (a badge read at the point). The
// controller registers each point it watches, by name, with the
// point's id and paired key, and is a Safe for a SafeZone:
//
//   AesCmacSafetyMac keyA(keyForPointA), keyB(keyForPointB);
//   LockoutTagout    loto(link, session);
//   loto.addPoint("Press 3 main disconnect", pointAId, keyA);
//   loto.addPoint("Press 3 air supply",      pointBId, keyB);
//   zone.addMember(loto, "Press 3 LOTO", code);
//   // safety task, every tick:
//   //   for each frame that came in: loto.onPacket(frame, wsafe::kFrameLen, now);
//   //   loto.poll(now);   // judges the points, polls them when due
//   //   link.flush();     // after every owner's poll(): one round
//
// Each point is polled every pollPeriodTicks (all in the same tick, so
// a link can put the polls for points behind one gateway, and other
// owners' devices there, in one datagram, sent at flush()) and answers
// each poll; a point sends at once when a lock goes on.
//
// Each point is in one of three states:
//   Unknown   no fresh answer since the controller or the point
//             started, or none for timeoutTicks while released: unsafe
//   Applied   a lock is on (either switch says so): unsafe. Sticky:
//             a point that goes silent while Applied stays Applied,
//             with its holder, until a fresh answer says released.
//             The truth is the lock on the hasp, not the radio.
//   Released  a fresh answer, both switches say no lock: safe
// The controller is safe only when every point is Released, at least
// one point is registered (an empty LockoutTagout watches nothing, so
// it is unsafe), and it has been reset since it last went unsafe.
//
// Removing a lock does not restart anything: like SafeDevice, it
// starts latched unsafe and latches again whenever it goes unsafe;
// reset() clears the latch only while every point is Released. Before
// pressing reset, the person restarting checks that everyone is clear,
// which is part of the lockout procedure, not something this can see.
//
// A controller restart loses nothing: the lock state lives on the
// points, which keep transmitting; every point starts Unknown and is
// learned again from the air.
//
// Only the holder removes their lock, and that is enforced by the lock
// (their key), not by this class: a point reports what its switches
// see. The holder id is the tag, for display and the audit log
// (setChangeCallback()). removePoint() takes a point out of the
// controller (decommissioned, or a dead transmitter), the electronic
// side of a supervisor's removal of a lock; it is an explicit call by
// the application, and the latch still needs a reset() afterwards.
//
// Channels: Safe1 is every point's first switch, Safe2 every point's
// second, so a point whose switches disagree is a Discrepancy to
// SafeInterlock (until the latch hides both).
//
// No dynamic allocation; kMaxPoints points, the names held by pointer
// (they must outlive this; string literals are fine).
class LockoutTagout : public Safe {
public:
    static constexpr size_t kMaxPoints = 8;

    enum class PointState : uint8_t {
        Unknown,
        Applied,
        Released,
    };

    // Called when a point's state or holder changes, from onPacket() or
    // poll(), for an audit log or a display. index is the point's
    // index (pointCount() order).
    using ChangeCallback = void (*)(LockoutTagout& loto, size_t index, void* context);

    // link must outlive this. session: the controller's, random and
    // nonzero at each boot (see WirelessSafetyFrame.h).
    LockoutTagout(wsafe::iSafetyLink& link, uint32_t session,
                  const wsafe::Peer::Config& config = wsafe::Peer::Config());

    // Registers a point. False if the name is empty, the id is already
    // registered, or kMaxPoints are. mac (the point's paired key) and
    // name must outlive this. The new point is Unknown: the controller
    // goes unsafe and latches until it is heard released and reset.
    bool addPoint(const char* name, uint32_t deviceId, const wsafe::iSafetyMac& mac);

    // Takes a point out. False if the id isn't registered. Leaves the
    // controller latched if it was; never makes it safe by itself.
    bool removePoint(uint32_t deviceId);

    // A whole frame, in the safety task.
    wsafe::Peer::Result onPacket(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick: polls the points when due; points without a
    // fresh answer for timeoutTicks stop counting as released.
    void poll(uint32_t nowTicks);

    // Clears the latch if every registered point is Released now
    // (and there is at least one). Returns whether it did.
    bool reset();

    bool latched() const { return latched_; }

    size_t      pointCount() const { return count_; }
    const char* pointName(size_t i) const { return i < count_ ? points_[i].name : nullptr; }
    uint32_t    pointId(size_t i) const { return i < count_ ? points_[i].peer.deviceId() : 0; }
    PointState  pointState(size_t i) const { return i < count_ ? points_[i].state : PointState::Unknown; }
    // Who applied the lock (0: not given). Kept while Applied.
    uint32_t    pointHolder(size_t i) const { return i < count_ ? points_[i].holder : 0; }
    // No fresh answers from the point (any state).
    bool        pointSilent(size_t i) const { return i < count_ ? !points_[i].peer.trusted() : true; }
    const wsafe::Peer* pointPeer(size_t i) const { return i < count_ ? &points_[i].peer : nullptr; }

    void setChangeCallback(ChangeCallback callback, void* context = nullptr) {
        changeCallback_        = callback;
        changeCallbackContext_ = context;
    }

    bool GetSafe1State() const override { return safe1_; }
    bool GetSafe2State() const override { return safe2_; }
    void SetSafe1Callback(SafeCallback callback, void* context = nullptr) override {
        safe1Callback_        = callback;
        safe1CallbackContext_ = context;
    }
    void SetSafe2Callback(SafeCallback callback, void* context = nullptr) override {
        safe2Callback_        = callback;
        safe2CallbackContext_ = context;
    }

private:
    struct Point {
        const char* name = nullptr;
        wsafe::Peer peer;
        PointState  state = PointState::Unknown;
        uint32_t    holder = 0;
        bool        released1 = false;   // trusted and switch 1 says no lock
        bool        released2 = false;
        bool        lateApplied = false;   // a late frame said a lock is on
        uint32_t    lateHolder = 0;
    };

    int  find(uint32_t deviceId) const;
    void updatePoint(size_t i);
    void update();
    void reportState(bool& field, SafeCallback callback, void* context, bool value);

    wsafe::iSafetyLink& link_;
    uint32_t            session_;
    wsafe::Peer::Config config_;
    Point               points_[kMaxPoints];
    size_t              count_ = 0;
    bool                latched_ = true;   // boot is latched unsafe

    bool           safe1_ = false;
    bool           safe2_ = false;
    SafeCallback   safe1Callback_ = nullptr;
    SafeCallback   safe2Callback_ = nullptr;
    void*          safe1CallbackContext_ = nullptr;
    void*          safe2CallbackContext_ = nullptr;
    ChangeCallback changeCallback_ = nullptr;
    void*          changeCallbackContext_ = nullptr;
};

// A lockout point's side: two switches that see a lock in place, and
// the holder's id. Answers the controller's polls, and sends at once
// when a lock goes on.
class WirelessLockTransmitter {
public:
    // Flag bits: set = that switch sees no lock. An all-zero frame is
    // "applied".
    static constexpr uint8_t kFlagSwitch1Released = 0x01;
    static constexpr uint8_t kFlagSwitch2Released = 0x02;
    static constexpr uint8_t kKnownFlags = kFlagSwitch1Released | kFlagSwitch2Released;

    // All references must outlive this. switch1/switch2: safe = no
    // lock seen by that switch. boot: see WirelessSafetyFrame.h.
    WirelessLockTransmitter(wsafe::iSafetyLink& link, const Safe& switch1, const Safe& switch2,
                            uint32_t deviceId, uint16_t boot, const wsafe::iSafetyMac& mac,
                            const wsafe::Responder::Config& config = wsafe::Responder::Config())
        : switch1_(switch1), switch2_(switch2),
          responder_(link, wsafe::Kind::Lock, deviceId, boot, mac, config) {}

    // Who is applying the lock (a badge read at the point); 0 for none.
    // Sent with every frame.
    void setHolder(uint32_t holderId) { holder_ = holderId; }

    // A whole frame from the controller (a poll).
    wsafe::Responder::PollResult onPacket(const uint8_t* data, size_t len, uint32_t nowTicks) {
        return responder_.onPacket(data, len, nowTicks);
    }

    // Call every tick, after onPacket() for what came in.
    void poll(uint32_t nowTicks);

    const wsafe::Responder& responder() const { return responder_; }

private:
    const Safe&      switch1_;
    const Safe&      switch2_;
    wsafe::Responder responder_;
    uint32_t         holder_ = 0;
};
