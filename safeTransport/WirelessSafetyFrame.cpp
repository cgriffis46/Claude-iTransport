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
}  // namespace

void encode(const Frame& frame, const iSafetyMac& mac, uint8_t out[kFrameLen]) {
    out[0] = kVersion;
    out[1] = static_cast<uint8_t>(frame.kind);
    out[2] = frame.flags;
    out[3] = 0;
    put32(out + 4, frame.deviceId);
    out[8] = static_cast<uint8_t>(frame.boot);
    out[9] = static_cast<uint8_t>(frame.boot >> 8);
    put32(out + 10, frame.seq);
    put32(out + 14, frame.holderId);
    mac.compute(out, kBodyLen, out + kBodyLen);
}

bool decode(const uint8_t* data, size_t len, Frame& out) {
    if (len != kFrameLen || data[0] != kVersion || data[3] != 0) return false;
    out.kind     = static_cast<Kind>(data[1]);
    out.flags    = data[2];
    out.deviceId = get32(data + 4);
    out.boot     = static_cast<uint16_t>(data[8] | (data[9] << 8));
    out.seq      = get32(data + 10);
    out.holderId = get32(data + 14);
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

// ---- Peer ----

void Peer::configure(uint32_t deviceId, Kind kind, uint8_t knownFlags, const iSafetyMac& mac,
                     const Config& config) {
    *this = Peer();
    deviceId_   = deviceId;
    kind_       = kind;
    knownFlags_ = knownFlags;
    mac_        = &mac;
    config_     = config;
    if (config_.framesToTrust == 0) config_.framesToTrust = 1;
}

Peer::Result Peer::accept(const uint8_t* data, size_t len, uint32_t nowTicks) {
    Frame f;
    if (!decode(data, len, f)) {
        ++stats_.badFrames;
        return Result::BadFrame;
    }
    if (f.deviceId != deviceId_) return Result::NotForUs;
    if (mac_ == nullptr || !verify(data, len, *mac_)) {
        ++stats_.badMacs;
        return Result::BadMac;
    }
    if (f.kind != kind_ || (f.flags & ~knownFlags_) != 0) {
        // Authentic but not what this receiver understands: a paired
        // device with other firmware. Trust starts again.
        ++stats_.badFrames;
        goodInRow_ = 0;
        trusted_   = false;
        return Result::BadFrame;
    }

    Result result = Result::Accepted;
    if (heardAny_) {
        if (f.boot < lastBoot_ || (f.boot == lastBoot_ && f.seq <= lastSeq_)) {
            ++stats_.stale;
            return Result::Stale;
        }
        if (f.boot != lastBoot_) {
            ++stats_.restarts;
            goodInRow_ = 0;   // it restarted: its state before is gone
            result = Result::Restarted;
        } else {
            stats_.lost += f.seq - lastSeq_ - 1;
        }
    }

    expire(nowTicks);   // silent before this frame: trust starts again
    ++stats_.accepted;
    heardAny_      = true;
    lastBoot_      = f.boot;
    lastSeq_       = f.seq;
    lastGoodTicks_ = nowTicks;
    flags_         = f.flags;
    holderId_      = f.holderId;
    if (goodInRow_ < config_.framesToTrust) ++goodInRow_;
    trusted_ = goodInRow_ >= config_.framesToTrust;
    return result;
}

void Peer::poll(uint32_t nowTicks) { expire(nowTicks); }

void Peer::expire(uint32_t nowTicks) {
    if (!heardAny_ || nowTicks - lastGoodTicks_ <= config_.timeoutTicks) return;
    if (goodInRow_ != 0) ++stats_.timeouts;
    goodInRow_ = 0;
    trusted_   = false;
}

// ---- Sender ----

Sender::Sender(iTransport& radio, Kind kind, uint32_t deviceId, uint16_t boot,
               const iSafetyMac& mac, const Config& config)
    : radio_(radio), kind_(kind), deviceId_(deviceId), boot_(boot), mac_(mac), config_(config) {
    if (config_.periodTicks == 0) config_.periodTicks = 1;
}

void Sender::poll(uint8_t flags, uint32_t holderId, uint32_t nowTicks) {
    const bool changed = sentAny_ && (flags != sentFlags_ || holderId != sentHolder_);
    if (sentAny_ && !changed && nowTicks - lastSendTicks_ < config_.periodTicks) return;

    Frame f;
    f.kind     = kind_;
    f.flags    = flags;
    f.deviceId = deviceId_;
    f.boot     = boot_;
    f.seq      = seq_;
    f.holderId = holderId;
    uint8_t* buf = tx_[txNext_];
    encode(f, mac_, buf);
    if (!radio_.write(buf, kFrameLen)) return;   // radio busy: next poll()

    ++seq_;
    txNext_ ^= 1;
    ++framesSent_;
    sentAny_       = true;
    sentFlags_     = flags;
    sentHolder_    = holderId;
    lastSendTicks_ = nowTicks;
}

}  // namespace wsafe
