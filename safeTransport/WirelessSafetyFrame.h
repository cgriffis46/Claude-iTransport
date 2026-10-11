#pragma once
#include <cstddef>
#include <cstdint>
#include "iTransport.h"

// What a wireless safety device (WirelessEStopTransmitter,
// WirelessLockTransmitter) and the controller that listens to it
// (WirelessEStopReceiver, LockoutTagout) share: the frame, its
// authentication, the transmitter's sending loop and the receiver's
// judgement of one transmitter ("peer").
//
// The radio is not chosen here. Transmitters send through an
// iTransport, where one write() is one packet (the radio's driver keeps
// the bytes until the packet is sent, as iTransport says). Receivers
// take whole packets through onPacket(), called by whoever owns the
// radio, in the safety task (not the radio's interrupt). LoRa is not a
// safety data path (see CLAUDE.md: duty cycle, airtime far above the
// response needed); a 2.4 GHz or sub-GHz FSK link at a few ms a frame
// is the kind of radio this assumes.
//
// The rule every receiver follows: silence is unsafe. A transmitter
// sends every periodTicks whatever its state, and at once when its
// state changes; a receiver that has had no good frame for
// timeoutTicks reports unsafe. Jamming, a flat battery, walking out of
// range: all stop the machine.
//
// Frame, 26 bytes, little-endian:
//   0      version   1
//   1      kind      1 = e-stop, 2 = lock
//   2      flags     kind-specific; unknown bits set: rejected
//   3      reserved  0
//   4-7    deviceId  the transmitter's unique id
//   8-9    boot      the transmitter's boot counter (kept in its flash)
//   10-13  seq       +1 every frame since that boot
//   14-17  holderId  who applied a lock (0: none or unknown); 0 for an e-stop
//   18-25  mac       first 8 bytes of a MAC over bytes 0-17, with the key
//                    paired to this transmitter (AesCmacSafetyMac)
//
// Why a MAC and not a CRC: anyone can transmit. Without a key, a
// stranger's transmitter (or a recording) could keep saying "not
// pressed" while the real e-stop is jammed. The MAC also catches
// corruption, so there is no separate CRC.
//
// Replay: a receiver takes only frames whose (boot, seq) is greater
// than the last it took from that transmitter. The transmitter must
// never repeat a (boot, seq), so it keeps its boot counter in
// non-volatile memory and adds one at every start (65535 starts, then
// it needs a new deviceId). Known gap: a receiver that has just
// started has no last (boot, seq), so it takes any authentic frame as
// its baseline; an old recording replayed while the real transmitter
// is jammed would be believed then. Closing that needs the receiver to
// send a challenge the transmitter echoes (a two-way radio), which is
// not built.
//
// Lost frames are normal on a radio: a gap in seq is counted, not a
// fault. A repeat or an older frame is ignored and counted (a fault
// would let anyone with a recording trip the machine at will; they can
// jam it anyway, but it need not be made easy).
namespace wsafe {

constexpr uint8_t kVersion  = 1;
constexpr size_t  kBodyLen  = 18;
constexpr size_t  kMacLen   = 8;
constexpr size_t  kFrameLen = kBodyLen + kMacLen;

enum class Kind : uint8_t {
    EStop = 1,
    Lock  = 2,
};

struct Frame {
    Kind     kind     = Kind::EStop;
    uint8_t  flags    = 0;
    uint32_t deviceId = 0;
    uint16_t boot     = 0;
    uint32_t seq      = 0;
    uint32_t holderId = 0;
};

// The paired key. compute() returns the first kMacLen bytes of the MAC
// of data; one object per paired transmitter, holding its key.
class iSafetyMac {
public:
    virtual ~iSafetyMac() = default;
    virtual void compute(const uint8_t* data, size_t len, uint8_t tag[kMacLen]) const = 0;
};

// Builds a frame with its MAC into out (kFrameLen bytes).
void encode(const Frame& frame, const iSafetyMac& mac, uint8_t out[kFrameLen]);

// Reads the layout only (length, version, reserved byte); the MAC is
// not checked. False if it is not a frame of this version.
bool decode(const uint8_t* data, size_t len, Frame& out);

// True if data (a whole frame) carries the right MAC for this key.
// Compares every byte, whatever the first difference.
bool verify(const uint8_t* data, size_t len, const iSafetyMac& mac);

// One transmitter as a receiver sees it. Not copyable in meaning, but
// default constructible so a controller can keep an array of them;
// configure() before use.
class Peer {
public:
    struct Config {
        uint32_t timeoutTicks  = 50;   // silent this long: unsafe
        uint32_t framesToTrust = 2;    // good frames after a start or silence before it counts
    };

    enum class Result {
        Accepted,    // authentic, newer: taken
        Restarted,   // authentic, newer boot: taken, trust starts again
        NotForUs,    // another transmitter's frame
        BadFrame,    // not a frame, wrong kind, or unknown flags with a good MAC
        BadMac,      // the MAC is wrong: corrupted or forged
        Stale,       // authentic but not newer: a repeat or a replay
    };

    struct Stats {
        uint32_t accepted = 0;
        uint32_t restarts = 0;      // the transmitter's boot counter went up
        uint32_t lost = 0;          // frames missing from the seq
        uint32_t badFrames = 0;
        uint32_t badMacs = 0;
        uint32_t stale = 0;
        uint32_t timeouts = 0;
    };

    Peer() = default;
    // mac must outlive this. knownFlags: the flag bits this kind uses.
    void configure(uint32_t deviceId, Kind kind, uint8_t knownFlags, const iSafetyMac& mac,
                   const Config& config);

    uint32_t deviceId() const { return deviceId_; }

    // A whole packet. Frames for other deviceIds come back NotForUs
    // without touching anything.
    Result accept(const uint8_t* data, size_t len, uint32_t nowTicks);

    // Call every tick: forgets trust once silent for timeoutTicks.
    void poll(uint32_t nowTicks);

    // Heard often enough, recently enough, since its last start.
    bool trusted() const { return trusted_; }
    bool heardAny() const { return heardAny_; }
    // The last accepted frame's flags and holder (0 until one).
    uint8_t  flags() const { return flags_; }
    uint32_t holderId() const { return holderId_; }
    const Stats& stats() const { return stats_; }

private:
    void expire(uint32_t nowTicks);

    uint32_t          deviceId_ = 0;
    Kind              kind_ = Kind::EStop;
    uint8_t           knownFlags_ = 0;
    const iSafetyMac* mac_ = nullptr;
    Config            config_;

    bool     heardAny_ = false;
    uint16_t lastBoot_ = 0;
    uint32_t lastSeq_ = 0;
    uint32_t lastGoodTicks_ = 0;
    uint32_t goodInRow_ = 0;       // since the last start or silence
    bool     trusted_ = false;
    uint8_t  flags_ = 0;
    uint32_t holderId_ = 0;
    Stats    stats_;
};

// A transmitter's sending loop: a frame every periodTicks, and one at
// once when the flags or holder change. Two buffers, because the
// radio may send from the buffer after write() returns.
class Sender {
public:
    struct Config {
        uint32_t periodTicks = 10;
    };

    // radio and mac must outlive this. boot: this start's boot counter
    // (one more than the last start's, kept in non-volatile memory).
    Sender(iTransport& radio, Kind kind, uint32_t deviceId, uint16_t boot,
           const iSafetyMac& mac, const Config& config);

    // Sends if a frame is due or the state changed. A radio still busy
    // with the last packet is tried again on the next poll().
    void poll(uint8_t flags, uint32_t holderId, uint32_t nowTicks);

    uint32_t framesSent() const { return framesSent_; }
    uint32_t nextSeq() const { return seq_; }

private:
    iTransport&       radio_;
    Kind              kind_;
    uint32_t          deviceId_;
    uint16_t          boot_;
    const iSafetyMac& mac_;
    Config            config_;

    uint8_t  tx_[2][kFrameLen] = {{0}};
    int      txNext_ = 0;
    uint32_t seq_ = 0;
    bool     sentAny_ = false;
    uint8_t  sentFlags_ = 0;
    uint32_t sentHolder_ = 0;
    uint32_t lastSendTicks_ = 0;
    uint32_t framesSent_ = 0;
};

}  // namespace wsafe
