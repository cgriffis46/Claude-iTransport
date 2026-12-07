#pragma once
#include <cstddef>
#include <cstdint>
#include "iBlobStore.h"
#include "iNvRam.h"

// An iBlobStore in two slots on a byte-addressable memory (iNvRam: an SPI
// FRAM), for a blob saved often (PLCTransport's retained tags, every change).
//
//     NvRamBlobStore::Config c;
//     c.base = 0;            // where the two slots start
//     c.slotBytes = 1024;    // each: a 16 byte header and up to 1008 bytes of blob
//     static NvRamBlobStore retainStore(fram, c);
//
// Each slot: a header (magic "NVB1", sequence number, length, CRC-32C of
// the sequence number, length and blob, all little-endian), then the blob.
// CRC-32C (Castagnoli), not CRC-32: a blob ending with its own CRC-32
// (PlcRetainCodec's) would make an outer CRC-32 blind to its contents. A
// save writes the slot that doesn't hold the newest blob: the blob first,
// then its header, then reads both back and checks the CRC. A power cut
// anywhere in that leaves the slot being written failing its CRC (or with
// its old header, whose CRC no longer matches the bytes under it), so
// load() takes the other: the old blob or the new, never a mix.
//
// load(): the valid slot with the newer sequence number (serial number
// arithmetic, so it wraps). Missing when neither slot has the magic (a new
// chip: an FRAM leaves the factory with no particular contents, so a magic
// must be found, not assumed); Failed when something is there but no slot
// is valid (a cut during the very first save looks like this too: it is
// reported, never taken as "nothing stored"). fellBack() says the newer
// slot was bad and the older was used.
//
// erase(): both headers zeroed. Missing afterwards.
class NvRamBlobStore : public iBlobStore {
public:
    static constexpr size_t kHeaderBytes = 16;

    struct Config {
        uint32_t base = 0;          // first byte of slot A; slot B follows it
        uint32_t slotBytes = 1024;  // each slot, header included
    };

    NvRamBlobStore(iNvRam& mem, const Config& cfg) : mem_(mem), cfg_(cfg) {}

    Load load(uint8_t* buf, size_t cap, size_t& len) override;
    bool save(const uint8_t* buf, size_t len) override;
    bool erase() override;

    size_t   maxBlob() const { return cfg_.slotBytes > kHeaderBytes ? cfg_.slotBytes - kHeaderBytes : 0; }
    bool     fellBack() const { return fellBack_; }
    uint32_t sequence() const { return seq_; }        // the newest slot's, after load() or save()
    uint32_t verifyFailures() const { return verifyFailures_; }   // a save read back wrong

    // CRC-32C (Castagnoli; "123456789" gives 0xE3069283), continuing from
    // crc (0 to start).
    static uint32_t crc32c(const uint8_t* data, size_t len, uint32_t crc = 0);

private:
    struct Slot {
        bool     magic = false;   // the header's magic is there
        bool     valid = false;   // and its CRC matches
        uint32_t seq = 0;
        uint32_t len = 0;
    };

    bool     fits() const;
    uint32_t slotAddr(int s) const { return cfg_.base + static_cast<uint32_t>(s) * cfg_.slotBytes; }
    bool     readSlot(int s, Slot& out);   // false: the memory failed
    bool     scan();                       // both slots; false: the memory failed

    iNvRam&  mem_;
    Config   cfg_;
    Slot     slots_[2];
    bool     scanned_ = false;
    bool     fellBack_ = false;
    uint32_t seq_ = 0;
    uint32_t verifyFailures_ = 0;
};
