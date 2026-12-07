#include "NvRamBlobStore.h"
#include <cstring>

namespace {
const uint8_t kMagic[4] = {'N', 'V', 'B', '1'};
constexpr size_t kChunk = 64;   // CRC'd through a buffer this size on the stack

void put32(uint8_t* p, uint32_t v) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint32_t get32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}
// a is newer than b (serial number arithmetic: wraps).
bool newer(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) > 0; }
}  // namespace

// CRC-32C (Castagnoli, reflected 0x82F63B78), NOT zlib's CRC-32: a blob
// that ends with its own CRC-32 (PlcRetainCodec's does) makes every outer
// CRC-32 over it the same whatever the blob holds, for a given length (CRC
// is affine, and a message followed by its own CRC leaves a constant
// remainder). With CRC-32 here, a header could pass over another blob of
// the same length; with a different polynomial it can't.
uint32_t NvRamBlobStore::crc32c(const uint8_t* data, size_t len, uint32_t crc) {
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ (0x82F63B78u & (0u - (crc & 1u)));
    }
    return ~crc;
}

bool NvRamBlobStore::fits() const {
    return cfg_.slotBytes > kHeaderBytes && mem_.size() >= cfg_.base &&
           (mem_.size() - cfg_.base) / 2 >= cfg_.slotBytes;
}

// The slot's header, and its CRC checked over the blob as stored.
bool NvRamBlobStore::readSlot(int s, Slot& out) {
    out = Slot();
    uint8_t h[kHeaderBytes];
    if (!mem_.read(slotAddr(s), h, sizeof h)) return false;
    out.magic = std::memcmp(h, kMagic, 4) == 0;
    if (!out.magic) return true;
    out.seq = get32(h + 4);
    out.len = get32(h + 8);
    if (out.len > maxBlob()) return true;   // not valid
    uint32_t crc = crc32c(h + 4, 8);
    uint8_t chunk[kChunk];
    for (uint32_t at = 0; at < out.len;) {
        const uint32_t n = out.len - at < kChunk ? out.len - at : static_cast<uint32_t>(kChunk);
        if (!mem_.read(slotAddr(s) + kHeaderBytes + at, chunk, n)) return false;
        crc = crc32c(chunk, n, crc);
        at += n;
    }
    out.valid = crc == get32(h + 12);
    return true;
}

bool NvRamBlobStore::scan() {
    scanned_ = false;
    if (!readSlot(0, slots_[0]) || !readSlot(1, slots_[1])) return false;
    scanned_ = true;
    return true;
}

iBlobStore::Load NvRamBlobStore::load(uint8_t* buf, size_t cap, size_t& len) {
    len = 0;
    fellBack_ = false;
    if (!fits() || !scan()) return Load::Failed;
    const Slot& a = slots_[0];
    const Slot& b = slots_[1];
    if (!a.magic && !b.magic) return Load::Missing;
    int best = -1;
    if (a.valid && (!b.valid || newer(a.seq, b.seq))) best = 0;
    else if (b.valid) best = 1;
    if (best < 0) return Load::Failed;
    const Slot& s = slots_[best];
    const Slot& other = slots_[1 - best];
    // The other slot carried a newer number but is bad: a cut save, or decay.
    fellBack_ = other.magic && !other.valid && newer(other.seq, s.seq);
    if (s.len > cap || (s.len > 0 && buf == nullptr)) return Load::Failed;
    if (s.len > 0 && !mem_.read(slotAddr(best) + kHeaderBytes, buf, s.len)) return Load::Failed;
    // Check what was read, not just what scan() saw.
    uint8_t h[8];
    put32(h, s.seq);
    put32(h + 4, s.len);
    uint8_t stored[4];
    if (!mem_.read(slotAddr(best) + 12, stored, 4)) return Load::Failed;
    if (crc32c(buf, s.len, crc32c(h, 8)) != get32(stored)) return Load::Failed;
    seq_ = s.seq;
    len = s.len;
    return Load::Ok;
}

bool NvRamBlobStore::save(const uint8_t* buf, size_t len) {
    if (!fits() || len > maxBlob() || (buf == nullptr && len != 0)) return false;
    if (!scanned_ && !scan()) return false;
    // Write over the slot that isn't the newest valid one.
    int target = 0;
    const Slot& a = slots_[0];
    const Slot& b = slots_[1];
    uint32_t seq = 1;
    if (a.valid && (!b.valid || newer(a.seq, b.seq))) {
        target = 1;
        seq = a.seq + 1;
    } else if (b.valid) {
        target = 0;
        seq = b.seq + 1;
    }
    uint8_t h[kHeaderBytes];
    std::memcpy(h, kMagic, 4);
    put32(h + 4, seq);
    put32(h + 8, static_cast<uint32_t>(len));
    put32(h + 12, crc32c(buf, len, crc32c(h + 4, 8)));
    const uint32_t at = slotAddr(target);
    // The blob, then the header: until the header lands the slot's old
    // header no longer matches what is under it.
    scanned_ = false;   // whatever happens, look again next time
    if (len > 0 && !mem_.write(at + kHeaderBytes, buf, len)) return false;
    if (!mem_.write(at, h, sizeof h)) return false;
    Slot check;
    if (!readSlot(target, check)) return false;
    if (!check.valid || check.seq != seq || check.len != len) {
        ++verifyFailures_;
        return false;
    }
    // The bytes read back must be these bytes, not just CRC-consistent ones.
    uint8_t chunk[kChunk];
    for (size_t off = 0; off < len;) {
        const size_t n = len - off < kChunk ? len - off : kChunk;
        if (!mem_.read(at + kHeaderBytes + static_cast<uint32_t>(off), chunk, n)) return false;
        if (std::memcmp(chunk, buf + off, n) != 0) {
            ++verifyFailures_;
            return false;
        }
        off += n;
    }
    slots_[target] = check;
    scanned_ = true;
    seq_ = seq;
    return true;
}

bool NvRamBlobStore::erase() {
    if (!fits()) return false;
    const uint8_t zero[kHeaderBytes] = {};
    scanned_ = false;
    return mem_.write(slotAddr(0), zero, sizeof zero) && mem_.write(slotAddr(1), zero, sizeof zero);
}
