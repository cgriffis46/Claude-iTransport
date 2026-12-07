#pragma once
#include <cstddef>
#include <cstdint>

// One small blob kept whole across resets and power cycles: PLCTransport's
// retained tags (PlcRetainSaver), a user table, settings. Load it whole,
// save it whole, erase it.
//
//   LittleFsBlobStore   a file on LittleFS (a temporary file renamed over it)
//   NvRamBlobStore      two slots on a byte-addressable memory (iNvRam: an
//                       SPI FRAM), the older overwritten
//
// save() is all or nothing: after a power cut during a save, load() gives
// the blob before it or the one being saved, never a mix. Blocking (the
// flash or the bus, every wait with a timeout), called from the owner's
// thread.
//
// Same shape as iAuth's auth::iUserStore (on its own branch at the time of
// writing), so one implementation can serve both.
class iBlobStore {
public:
    enum class Load : uint8_t {
        Ok,
        Missing,   // nothing stored yet (a new device, or after erase())
        Failed,    // something is stored but couldn't be read, or is corrupt,
                   // or is longer than cap: never to be taken as Missing
    };

    virtual ~iBlobStore() {}

    // The blob into buf (cap bytes); len: its length (0 unless Ok).
    virtual Load load(uint8_t* buf, size_t cap, size_t& len) = 0;
    // The whole blob, replacing what was stored; all or nothing.
    virtual bool save(const uint8_t* buf, size_t len) = 0;
    // A factory reset or a cold start: Missing afterwards.
    virtual bool erase() = 0;
};
