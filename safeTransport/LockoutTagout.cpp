#include "LockoutTagout.h"
#include "SafeInterlock.h"

LockoutTagout::LockoutTagout(wsafe::iSafetyLink& link, uint32_t session,
                             const wsafe::Peer::Config& config)
    : link_(link), session_(session), config_(config) {}

int LockoutTagout::find(uint32_t deviceId) const {
    for (size_t i = 0; i < count_; ++i) {
        if (points_[i].peer.deviceId() == deviceId) return static_cast<int>(i);
    }
    return -1;
}

bool LockoutTagout::addPoint(const char* name, uint32_t deviceId, const wsafe::iSafetyMac& mac) {
    if (name == nullptr || name[0] == '\0' || count_ >= kMaxPoints || find(deviceId) >= 0) {
        return false;
    }
    Point& p = points_[count_];
    p = Point();
    p.name = name;
    p.peer.configure(deviceId, wsafe::Kind::Lock, WirelessLockTransmitter::kKnownFlags, mac,
                     session_, config_);
    ++count_;
    update();
    return true;
}

bool LockoutTagout::removePoint(uint32_t deviceId) {
    const int at = find(deviceId);
    if (at < 0) return false;
    for (size_t i = static_cast<size_t>(at); i + 1 < count_; ++i) points_[i] = points_[i + 1];
    --count_;
    points_[count_] = Point();
    update();
    return true;
}

wsafe::Peer::Result LockoutTagout::onPacket(const uint8_t* data, size_t len, uint32_t nowTicks) {
    wsafe::Frame f;
    if (!wsafe::decode(data, len, f)) return wsafe::Peer::Result::BadFrame;
    const int at = find(f.deviceId);
    if (at < 0) return wsafe::Peer::Result::NotForUs;
    Point& p = points_[at];
    const wsafe::Peer::Result r = p.peer.accept(data, len, nowTicks);
    if (r == wsafe::Peer::Result::Late &&
        (f.flags & WirelessLockTransmitter::kKnownFlags) != WirelessLockTransmitter::kKnownFlags) {
        // Not fresh, so it can't make anything safe, but a lock going on
        // counts at once, trusted or not.
        p.lateApplied = true;
        p.lateHolder  = f.holderId;
    }
    update();
    return r;
}

void LockoutTagout::poll(uint32_t nowTicks) {
    for (size_t i = 0; i < count_; ++i) points_[i].peer.poll(link_, nowTicks);
    update();
}

bool LockoutTagout::reset() {
    bool allReleased = count_ > 0;
    for (size_t i = 0; i < count_; ++i) {
        if (!points_[i].released1 || !points_[i].released2) allReleased = false;
    }
    if (allReleased) latched_ = false;
    update();
    return !latched_;
}

// Works out one point's state from what was last heard.
void LockoutTagout::updatePoint(size_t i) {
    Point&            p   = points_[i];
    const PointState  was = p.state;
    const uint32_t    wasHolder = p.holder;
    const wsafe::Peer& peer = p.peer;

    if (peer.trusted()) {
        p.released1 = (peer.flags() & WirelessLockTransmitter::kFlagSwitch1Released) != 0;
        p.released2 = (peer.flags() & WirelessLockTransmitter::kFlagSwitch2Released) != 0;
        if (p.released1 && p.released2) {
            p.state  = PointState::Released;
            p.holder = 0;
        } else {
            p.state  = PointState::Applied;
            p.holder = peer.holderId();
        }
    } else {
        p.released1 = false;
        p.released2 = false;
        if (p.lateApplied) {
            p.state  = PointState::Applied;
            p.holder = p.lateHolder;
        } else if (p.state != PointState::Applied) {
            // Applied stays Applied through silence; anything else is unknown.
            p.state = PointState::Unknown;
        }
    }
    p.lateApplied = false;

    if ((p.state != was || p.holder != wasHolder) && changeCallback_) {
        changeCallback_(*this, i, changeCallbackContext_);
    }
}

void LockoutTagout::update() {
    bool all1 = count_ > 0;
    bool all2 = count_ > 0;
    for (size_t i = 0; i < count_; ++i) {
        updatePoint(i);
        all1 = all1 && points_[i].released1;
        all2 = all2 && points_[i].released2;
    }
    // Going unsafe is immediate and latches; only reset() clears it.
    if (!all1 || !all2) latched_ = true;
    reportState(safe1_, safe1Callback_, safe1CallbackContext_, !latched_ && all1);
    reportState(safe2_, safe2Callback_, safe2CallbackContext_, !latched_ && all2);
}

void LockoutTagout::reportState(bool& field, SafeCallback callback, void* context, bool value) {
    const bool changed = field != value;
    field = value;
    if (changed && callback) callback(*this, context);
}

void WirelessLockTransmitter::poll(uint32_t nowTicks) {
    uint8_t flags = 0;
    if (SafeInterlock::isFullySafe(switch1_)) flags |= kFlagSwitch1Released;
    if (SafeInterlock::isFullySafe(switch2_)) flags |= kFlagSwitch2Released;
    responder_.poll(flags, holder_, nowTicks);
}
