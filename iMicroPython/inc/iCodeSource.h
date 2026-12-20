// Where a program's barcodes come from (the `barcode` module,
// modules/barcode): a vision node's reads, handed one at a time to the
// program, which sends on those it wants. iVision's ScriptFilter is one.
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace upy {

struct Code {
    uint32_t    token = 0;     // names the code to accept(); never 0
    uint32_t    seq = 0;       // the node's event number
    uint32_t    trigger = 0;   // 0 in continuous mode
    uint32_t    tMs = 0;       // when it was seen, the node's ms clock
    uint64_t    utcMs = 0;     // Unix ms; 0 when the node has no clock
    const char* format = "";   // "EAN-13", "QRCode"...
    const char* text = "";     // len bytes, not NUL-ended
    size_t      len = 0;
    bool        truncated = false;
};

// Both calls come from the program's thread only.
class iCodeSource {
public:
    virtual ~iCodeSource() = default;
    // The next code, waiting up to waitMs (0: only looks). true: out is
    // filled, its strings valid until the next call. The Runner waits in
    // pieces of Config::sliceMs, so a stop is seen between them.
    virtual bool next(Code& out, uint32_t waitMs) = 0;
    // Sends on the code with that token (one of the last few next() gave),
    // labelled (label: NUL-ended, up to 32 bytes, may be empty). false: not
    // sent (too old, sent already, the way out full).
    virtual bool accept(uint32_t token, const char* label) = 0;
};

} // namespace upy
