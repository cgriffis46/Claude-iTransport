#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// What a networked safety device (WirelessEStopTransmitter,
// WirelessLockTransmitter) and the zone controller that watches it
// (WirelessEStopReceiver, LockoutTagout) share: the frame, its
// authentication, the device's side of the protocol (Responder) and
// the controller's judgement of one device (Peer).
//
// The network is a black channel: Wi-Fi, Bluetooth, CAN, a gateway,
// Ethernet, in any combination, none of it trusted. Everything the
// controller relies on is checked end to end, between the device and
// the controller, so a gateway passes frames through unchanged and
// can't fake anything.
//
// The controller drives the protocol. Every pollPeriodTicks it sends
// each device a poll carrying its session (a random number chosen at
// boot) and its own clock. The device answers at once with its state,
// echoing both. The controller then knows how old the answer is
// (now - echoed time), so a frame held up in an access point's buffer,
// or recorded and played back later, is recognised as late however
// new it looks. The device also sends at once, without waiting for a
// poll, when its state turns unsafe (an e-stop pressed, a lock
// applied), so an e-stop costs one packet's latency while the network
// is good; the worst case is the timeout.
//
// The rule: going unsafe needs no proof of freshness, staying safe
// does. A late, authentic frame can only clear flag bits (make things
// less safe); a frame counts toward "safe" only if it echoes this
// controller's session and a poll time under timeoutTicks old. A device
// whose last such frame is older than that is unsafe.
//
// The polling rate is the network load, and the controller sets it,
// so the load is known: devices send nothing periodic of their own.
// Polls for devices behind one gateway can go in one datagram
// (FrameBundle, forEachFrame), and their answers come back the same
// way. Frames are all kFrameLen long, so a datagram is just frames end
// to end.
//
// Frame, 34 bytes, little-endian, the same layout both ways:
//   0      version   2
//   1      kind      1 e-stop status, 2 lock status, 0x81 poll
//   2      flags     status: kind-specific, unknown bits rejected; poll: 0
//   3      reserved  0
//   4-7    deviceId  the device's unique id (to or from)
//   8-11   session   the controller's, chosen at random at its boot
//   12-15  time      the controller's ticks when it sent the poll
//   16-17  boot      status: the device's boot counter (kept in its
//                    flash, +1 each start); poll: 0
//   18-21  seq       status: +1 every frame since that boot; poll: 0
//   22-25  holderId  status: who applied a lock (0: none or unknown)
//   26-33  mac       first 8 bytes of a MAC over bytes 0-25, with the
//                    key paired to this device (AesCmacSafetyMac)
//
// Both directions carry the device's key, so neither side can be
// impersonated: a forged poll with a time in the future (to collect
// answers to play back later) is refused by the device.
//
// Replay: the controller takes only status frames whose (boot, seq) is
// greater than the last it took from that device. A recording made
// before the controller restarted carries the old session, so it can't
// make anything safe after the restart (the gap the one-way version
// had). The session must be random and nonzero each boot (the F207's
// RNG; general knowledge that it has one, not checked here); 0 makes
// every frame late, so nothing is ever safe.
//
// Lost frames are normal: a gap in seq is counted, not a fault. A
// repeat or an older frame is ignored and counted.
//
// Classic CAN carries 8 bytes a frame; a 34 byte frame needs CAN FD
// (48 byte frames) or segmenting (not built) on that hop.
namespace wsafe {

constexpr uint8_t kVersion  = 2;
constexpr size_t  kBodyLen  = 26;
constexpr size_t  kMacLen   = 8;
constexpr size_t  kFrameLen = kBodyLen + kMacLen;

enum class Kind : uint8_t {
    EStop = 1,
    Lock  = 2,
    Poll  = 0x81,
};

struct Frame {
    Kind     kind     = Kind::EStop;
    uint8_t  flags    = 0;
    uint32_t deviceId = 0;
    uint32_t session  = 0;
    uint32_t time     = 0;
    uint16_t boot     = 0;
    uint32_t seq      = 0;
    uint32_t holderId = 0;
};

// The paired key. compute() gives the first kMacLen bytes of the MAC
// of data; one object per paired device, holding its key.
class iSafetyMac {
public:
    virtual ~iSafetyMac() = default;
    virtual void compute(const uint8_t* data, size_t len, uint8_t tag[kMacLen]) const = 0;
};

// Where frames go. The device side sends to its controller (deviceId is
// its own); the controller side sends to the device (or to the gateway
// it sits behind, which the link maps). send() copies the frame before
// it returns; false if it couldn't be queued (it is tried again on a
// later poll). flush() ends a round of polls: a link that bundles
// frames for a gateway sends the bundle then. The application calls
// it, once a tick after every owner's poll() (an e-stop receiver and a
// LockoutTagout share a round), not the owners.
class iSafetyLink {
public:
    virtual ~iSafetyLink() = default;
    virtual bool send(uint32_t deviceId, const uint8_t* frame, size_t len) = 0;
    virtual void flush() {}
};

// Builds a frame with its MAC into out (kFrameLen bytes).
void encode(const Frame& frame, const iSafetyMac& mac, uint8_t out[kFrameLen]);

// Reads the layout only (length, version, reserved byte); the MAC is
// not checked. False if it is not a frame of this version.
bool decode(const uint8_t* data, size_t len, Frame& out);

// True if data (a whole frame) carries the right MAC for this key.
// Compares every byte, whatever the first difference.
bool verify(const uint8_t* data, size_t len, const iSafetyMac& mac);

// Calls fn(frame) for each frame of a datagram holding frames end to
// end. A datagram that isn't a whole number of frames is refused whole
// (returns 0, fn never called); otherwise returns the number of frames.
template <typename Fn>
size_t forEachFrame(const uint8_t* data, size_t len, Fn fn) {
    if (len == 0 || len % kFrameLen != 0) return 0;
    for (size_t off = 0; off < len; off += kFrameLen) fn(data + off);
    return len / kFrameLen;
}

// Frames collected into one datagram (for a gateway). No allocation.
template <size_t N>
class FrameBundle {
public:
    bool add(const uint8_t* frame) {
        if (count_ >= N) return false;
        std::memcpy(buf_ + count_ * kFrameLen, frame, kFrameLen);
        ++count_;
        return true;
    }
    const uint8_t* data() const { return buf_; }
    size_t size() const { return count_ * kFrameLen; }
    size_t count() const { return count_; }
    bool   full() const { return count_ >= N; }
    void   clear() { count_ = 0; }

private:
    uint8_t buf_[N * kFrameLen] = {0};
    size_t  count_ = 0;
};

// One device as the controller sees it. Default constructible so a
// controller can keep an array of them; configure() before use.
class Peer {
public:
    struct Config {
        uint32_t pollPeriodTicks = 50;    // a poll to the device every this many ticks
        uint32_t timeoutTicks    = 150;   // unsafe once the newest fresh answer's poll is older
        uint32_t framesToTrust   = 2;     // fresh answers after a start or silence before it counts
        uint32_t rxBudgetPerPoll = 16;    // frames taken from it per poll period; more are dropped unchecked
    };

    enum class Result {
        Accepted,      // authentic, newer, fresh: taken
        Restarted,     // as Accepted, but a newer boot: trust starts again
        Late,          // authentic and newer, but not fresh (old poll, other session):
                       // it can only make things less safe
        NotForUs,      // another device's frame
        BadFrame,      // not a frame, a poll, the wrong kind, or unknown flags
        BadMac,        // the MAC is wrong: corrupted or forged
        Stale,         // authentic but not newer: a repeat or a replay
        RateLimited,   // over the budget: dropped before the MAC was checked
    };

    struct Stats {
        uint32_t accepted = 0;
        uint32_t restarts = 0;      // the device's boot counter went up
        uint32_t lost = 0;          // frames missing from the seq
        uint32_t late = 0;
        uint32_t badFrames = 0;
        uint32_t badMacs = 0;
        uint32_t stale = 0;
        uint32_t rateLimited = 0;
        uint32_t timeouts = 0;
        uint32_t pollsSent = 0;
        uint32_t pollsNotSent = 0;  // the link refused them
    };

    Peer() = default;
    // mac must outlive this. knownFlags: the flag bits this kind uses
    // (all set = fully safe). session: this controller's, random and
    // nonzero, the same for every device.
    void configure(uint32_t deviceId, Kind kind, uint8_t knownFlags, const iSafetyMac& mac,
                   uint32_t session, const Config& config);

    uint32_t deviceId() const { return deviceId_; }

    // A whole frame. Frames for other devices come back NotForUs
    // without touching anything.
    Result accept(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick: forgets trust once the newest fresh answer is
    // too old, and sends a poll when one is due. True if it sent one.
    bool poll(iSafetyLink& link, uint32_t nowTicks);

    // Fresh answers often enough, the newest under timeoutTicks old.
    bool trusted() const { return trusted_; }
    bool heardAny() const { return heardAny_; }
    // The device's flags and holder as last heard (0 until heard).
    // Late frames can clear flag bits but never set them.
    uint8_t  flags() const { return flags_; }
    uint32_t holderId() const { return holderId_; }
    // The newest fresh answer's round trip: received - poll sent.
    uint32_t lastRoundTripTicks() const { return lastRoundTrip_; }
    const Stats& stats() const { return stats_; }

private:
    void expire(uint32_t nowTicks);

    uint32_t          deviceId_ = 0;
    Kind              kind_ = Kind::EStop;
    uint8_t           knownFlags_ = 0;
    const iSafetyMac* mac_ = nullptr;
    uint32_t          session_ = 0;
    Config            config_;

    // Polling.
    bool     polledAny_ = false;
    uint32_t lastPollTicks_ = 0;
    uint32_t budget_ = 0;

    // The device.
    bool     heardAny_ = false;    // any authentic status frame
    uint16_t lastBoot_ = 0;
    uint32_t lastSeq_ = 0;
    bool     haveFresh_ = false;   // lastEcho_ is a fresh answer's poll time
    uint32_t lastEcho_ = 0;
    uint32_t lastRoundTrip_ = 0;
    uint32_t goodInRow_ = 0;       // fresh answers since the last start or silence
    bool     trusted_ = false;
    uint8_t  flags_ = 0;
    uint32_t holderId_ = 0;
    Stats    stats_;
};

// A device's side: answers the controller's polls, and sends at once
// when its state turns unsafe.
class Responder {
public:
    struct Config {
        uint32_t eventRepeats  = 2;   // frames sent for each unsafe change (the first at once)
        uint32_t eventGapTicks = 5;   // at least this long between them: a chattering
                                      // contact sends at most one frame per gap
    };

    enum class PollResult {
        Accepted,   // a new poll: answered on the next poll()
        NotForUs,
        BadFrame,   // not a poll, or session 0
        BadMac,
        Old,        // this session, but not newer than the last poll: ignored
    };

    // link and mac must outlive this. boot: this start's boot counter,
    // one more than the last start's, kept in non-volatile memory.
    Responder(iSafetyLink& link, Kind kind, uint32_t deviceId, uint16_t boot,
              const iSafetyMac& mac, const Config& config);

    // A whole frame from the controller.
    PollResult onPacket(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick with the device's state: answers a poll that came
    // in, sends an unsafe change at once. A link that refuses is tried
    // again on the next poll().
    void poll(uint8_t flags, uint32_t holderId, uint32_t nowTicks);

    uint32_t framesSent() const { return framesSent_; }
    uint32_t pollsHeard() const { return pollsHeard_; }
    // Whether an authentic poll came in within the last `ticks` (for an
    // indicator on the device: "the controller can't hear me").
    bool     heardPollWithin(uint32_t nowTicks, uint32_t ticks) const {
        return pollsHeard_ != 0 && nowTicks - lastPollTicks_ <= ticks;
    }

private:
    bool send(uint8_t flags, uint32_t holderId, uint32_t nowTicks);

    iSafetyLink&      link_;
    Kind              kind_;
    uint32_t          deviceId_;
    uint16_t          boot_;
    const iSafetyMac& mac_;
    Config            config_;

    uint32_t seq_ = 0;
    bool     haveSession_ = false;
    uint32_t session_ = 0;
    uint32_t pollTime_ = 0;
    uint32_t lastPollTicks_ = 0;
    uint32_t pollsHeard_ = 0;
    bool     replyDue_ = false;

    bool     seenFlags_ = false;
    uint8_t  lastFlags_ = 0;
    uint32_t eventsLeft_ = 0;
    bool     sentAny_ = false;
    uint32_t lastSendTicks_ = 0;
    uint32_t framesSent_ = 0;
};

}  // namespace wsafe
