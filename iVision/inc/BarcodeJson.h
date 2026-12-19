#pragma once
#include <cstddef>
#include <cstdint>
#include "iBarcodeSink.h"

namespace vision {

// The messages the node sends, as JSON (README.md has the schema):
//
//   {"v":1,"node":"line1-bc","boot":3735928559,"seq":42,"event":"read","trigger":7,
//    "format":"EAN-13","text":"4006381333931","utc":"2026-12-17T12:34:56.789Z",
//    "frame":1234,"frames":3,"decode_us":8120}
//   {"v":1,"node":"line1-bc","boot":3735928559,"seq":43,"event":"noread","trigger":8,
//    "utc":"2026-12-17T12:34:58.002Z","frames":15}
//
// "trigger" and "frames" only in triggered mode; "utc" only when the node
// knows the time. The text is escaped for JSON and checked as UTF-8: bytes
// that aren't (a binary QR code) become U+FFFD in "text", and the raw bytes
// also go in "hex". "truncated":true when the code held more than kMaxText.
// "label" when a script accepted the read with one (ScriptFilter), escaped
// as the text is.
// No allocation, no printf.

// Who sends: the node's name (the AWS thing name) and this start's
// number (random at each start, so seq restarting from 1 is told apart).
struct NodeIdentity {
    const char* node = "";
    uint32_t    boot = 0;
};

// The node's health, sent every few seconds (and the will, "offline").
struct NodeStatus {
    const char* state = "online";   // "online" or "offline"
    uint64_t    utcMs = 0;          // 0: not known
    uint32_t    uptimeS = 0;
    const char* mode = "continuous";
    const char* camera = "ok";      // "ok", "stale", "failed"
    uint32_t    frames = 0;         // the node's
    uint32_t    dropped = 0;        // frames the decoder never saw (FrameSlot)
    uint32_t    reads = 0;
    uint32_t    noReads = 0;
    uint32_t    triggers = 0;
    uint32_t    overlaps = 0;
    uint32_t    decodeUsMax = 0;
    uint32_t    outbox = 0;         // messages waiting to be sent
    uint32_t    lost = 0;           // messages thrown away because the outbox was full
    // With a script (ScriptFilter): "running", "ended", "failed"; nullptr:
    // no script, and none of these fields is sent.
    const char* script = nullptr;
    uint32_t    scriptAccepted = 0; // reads the script sent on
    uint32_t    scriptDropped = 0;  // reads lost before the script saw them (queue full, no script running)
};

// Enough for any event: kMaxText bytes escaped (6 each at worst), their
// hex (2 each), a label escaped and the other fields.
constexpr size_t kMaxEventJson = 4864;
constexpr size_t kMaxStatusJson = 640;

// The JSON in out, NUL-ended; returns its length, or 0 if cap is too small.
size_t encodeEventJson(const BarcodeEvent& e, const NodeIdentity& id, char* out, size_t cap);
// Only the fields the state needs: "offline" carries v, node, boot and state.
size_t encodeStatusJson(const NodeStatus& s, const NodeIdentity& id, char* out, size_t cap);

// "2026-12-17T12:34:56.789Z" (24 characters and a NUL) from Unix ms.
void formatUtcMs(uint64_t utcMs, char out[25]);

// true if the n bytes are well-formed UTF-8 (no overlongs, surrogates or
// code points past U+10FFFF).
bool isUtf8(const char* s, size_t n);

}  // namespace vision
