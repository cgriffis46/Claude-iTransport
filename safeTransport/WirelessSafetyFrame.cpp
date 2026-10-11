#include "WirelessSafetyFrame.h"

namespace wsafe {

namespace {
void put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}
uint32_t get32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
// a is after b on a wrapping clock.
bool after(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) > 0; }
}  // namespace

void encode(const Frame& frame, const iSafetyMac& mac, uint8_t out[kFrameLen]) {
    out[0] = kVersion;
    out[1] = static_cast<uint8_t>(frame.kind);
    out[2] = frame.flags;
    out[3] = 0;
    put32(out + 4, frame.deviceId);
    put32(out + 8, frame.session);
    put32(out + 12, frame.time);
    out[16] = static_cast<uint8_t>(frame.boot);
    out[17] = static_cast<uint8_t>(frame.boot >> 8);
    put32(out + 18, frame.seq);
    put32(out + 22, frame.holderId);
    mac.compute(out, kBodyLen, out + kBodyLen);
}

bool decode(const uint8_t* data, size_t len, Frame& out) {
    if (len != kFrameLen || data[0] != kVersion || data[3] != 0) return false;
    out.kind     = static_cast<Kind>(data[1]);
    out.flags    = data[2];
    out.deviceId = get32(data + 4);
    out.session  = get32(data + 8);
    out.time     = get32(data + 12);
    out.boot     = static_cast<uint16_t>(data[16] | (data[17] << 8));
    out.seq      = get32(data + 18);
    out.holderId = get32(data + 22);
    return true;
}

bool verify(const uint8_t* data, size_t len, const iSafetyMac& mac) {
    if (len != kFrameLen) return false;
    uint8_t tag[kMacLen];
    mac.compute(data, kBodyLen, tag);
    uint8_t diff = 0;
    for (size_t i = 0; i < kMacLen; ++i) diff |= static_cast<uint8_t>(tag[i] ^ data[kBodyLen + i]);
    return diff == 0;
}

// ---- Peer (the controller's side) ----

void Peer::configure(uint32_t deviceId, Kind kind, uint8_t knownFlags, const iSafetyMac& mac,
                     uint32_t session, const Config& config) {
    *this = Peer();
    deviceId_   = deviceId;
    kind_       = kind;
    knownFlags_ = knownFlags;
    mac_        = &mac;
    session_    = session;
    config_     = config;
    if (config_.pollPeriodTicks == 0) config_.pollPeriodTicks = 1;
    if (config_.framesToTrust == 0) config_.framesToTrust = 1;
    if (config_.rxBudgetPerPoll == 0) config_.rxBudgetPerPoll = 1;
    budget_ = config_.rxBudgetPerPoll;
}

Peer::Result Peer::accept(const uint8_t* data, size_t len, uint32_t nowTicks) {
    Frame f;
    if (!decode(data, len, f)) {
        ++stats_.badFrames;
        return Result::BadFrame;
    }
    if (f.deviceId != deviceId_) return Result::NotForUs;
    // Before the MAC, which is the expensive part: a device (or someone
    // using its id) sending far more than the protocol needs can't eat
    // the safety task's time. Its own frames then go unheard too, which
    // ends in a timeout: unsafe.
    if (budget_ == 0) {
        ++stats_.rateLimited;
        return Result::RateLimited;
    }
    --budget_;
    if (mac_ == nullptr || !verify(data, len, *mac_)) {
        ++stats_.badMacs;
        return Result::BadMac;
    }
    if (f.kind != kind_ || (f.flags & ~knownFlags_) != 0) {
        // Authentic but not what this controller understands (a poll
        // looped back, other firmware): trust starts again.
        ++stats_.badFrames;
        goodInRow_ = 0;
        trusted_   = false;
        return Result::BadFrame;
    }

    bool restarted = false;
    if (heardAny_) {
        if (f.boot < lastBoot_ || (f.boot == lastBoot_ && f.seq <= lastSeq_)) {
            ++stats_.stale;
            return Result::Stale;
        }
        if (f.boot != lastBoot_) {
            ++stats_.restarts;
            goodInRow_ = 0;   // it restarted: what it said before is gone
            trusted_   = false;
            restarted  = true;
        } else {
            stats_.lost += f.seq - lastSeq_ - 1;
        }
    }
    heardAny_ = true;
    lastBoot_ = f.boot;
    lastSeq_  = f.seq;

    expire(nowTicks);
    // Fresh: it answers a poll of this session, sent under timeoutTicks
    // ago. A time we haven't reached yet makes the age huge: not fresh.
    const uint32_t age   = nowTicks - f.time;
    const bool     fresh = session_ != 0 && f.session == session_ && age <= config_.timeoutTicks;
    if (!fresh) {
        // Only less safe: clear the bits it clears, never set any.
        ++stats_.late;
        flags_ &= f.flags;
        if (f.flags != knownFlags_) holderId_ = f.holderId;
        return Result::Late;
    }

    ++stats_.accepted;
    flags_    = f.flags;
    holderId_ = f.holderId;
    if (!haveFresh_ || after(f.time, lastEcho_)) lastEcho_ = f.time;
    haveFresh_     = true;
    lastRoundTrip_ = age;
    if (goodInRow_ < config_.framesToTrust) ++goodInRow_;
    trusted_ = goodInRow_ >= config_.framesToTrust;
    return restarted ? Result::Restarted : Result::Accepted;
}

bool Peer::poll(iSafetyLink& link, uint32_t nowTicks) {
    expire(nowTicks);
    if (polledAny_ && nowTicks - lastPollTicks_ < config_.pollPeriodTicks) return false;

    Frame f;
    f.kind     = Kind::Poll;
    f.deviceId = deviceId_;
    f.session  = session_;
    f.time     = nowTicks;
    uint8_t buf[kFrameLen];
    encode(f, *mac_, buf);
    if (!link.send(deviceId_, buf, kFrameLen)) {
        ++stats_.pollsNotSent;
        return false;   // tried again next tick
    }
    ++stats_.pollsSent;
    polledAny_     = true;
    lastPollTicks_ = nowTicks;
    budget_        = config_.rxBudgetPerPoll;
    return true;
}

void Peer::expire(uint32_t nowTicks) {
    if (!haveFresh_ || nowTicks - lastEcho_ <= config_.timeoutTicks) return;
    if (goodInRow_ != 0) ++stats_.timeouts;
    haveFresh_ = false;
    goodInRow_ = 0;
    trusted_   = false;
}

// ---- Responder (the device's side) ----

Responder::Responder(iSafetyLink& link, Kind kind, uint32_t deviceId, uint16_t boot,
                     const iSafetyMac& mac, const Config& config)
    : link_(link), kind_(kind), deviceId_(deviceId), boot_(boot), mac_(mac), config_(config) {
    if (config_.eventRepeats == 0) config_.eventRepeats = 1;
}

Responder::PollResult Responder::onPacket(const uint8_t* data, size_t len, uint32_t nowTicks) {
    Frame f;
    if (!decode(data, len, f)) return PollResult::BadFrame;
    if (f.deviceId != deviceId_) return PollResult::NotForUs;
    if (!verify(data, len, mac_)) return PollResult::BadMac;
    if (f.kind != Kind::Poll || f.session == 0) return PollResult::BadFrame;
    // Within one session the controller's time only goes forward, so an
    // older poll is a replay: answering it would only make our frames
    // look late. A new session is the controller restarting.
    if (haveSession_ && f.session == session_ && !after(f.time, pollTime_)) return PollResult::Old;

    haveSession_   = true;
    session_       = f.session;
    pollTime_      = f.time;
    lastPollTicks_ = nowTicks;
    ++pollsHeard_;
    replyDue_ = true;
    return PollResult::Accepted;
}

void Responder::poll(uint8_t flags, uint32_t holderId, uint32_t nowTicks) {
    // A bit cleared is a change toward unsafe: send it now, and again.
    // A change toward safe waits for the next poll (a reset is needed
    // anyway, so there is no hurry).
    if (seenFlags_ && (lastFlags_ & ~flags) != 0) eventsLeft_ = config_.eventRepeats;
    seenFlags_ = true;
    lastFlags_ = flags;

    if (replyDue_) {
        if (send(flags, holderId, nowTicks)) {
            replyDue_ = false;
            if (eventsLeft_ > 0) --eventsLeft_;   // this one carries the change too
        }
    } else if (eventsLeft_ > 0 && (!sentAny_ || nowTicks - lastSendTicks_ >= config_.eventGapTicks)) {
        if (send(flags, holderId, nowTicks)) --eventsLeft_;
    }
}

bool Responder::send(uint8_t flags, uint32_t holderId, uint32_t nowTicks) {
    Frame f;
    f.kind     = kind_;
    f.flags    = flags;
    f.deviceId = deviceId_;
    f.session  = session_;    // 0 until a poll is heard: late, but an unsafe change still counts
    f.time     = pollTime_;
    f.boot     = boot_;
    f.seq      = seq_;
    f.holderId = holderId;
    uint8_t buf[kFrameLen];
    encode(f, mac_, buf);
    if (!link_.send(deviceId_, buf, kFrameLen)) return false;
    ++seq_;
    ++framesSent_;
    sentAny_       = true;
    lastSendTicks_ = nowTicks;
    return true;
}

}  // namespace wsafe
