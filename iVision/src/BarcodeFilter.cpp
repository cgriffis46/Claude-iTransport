#include "BarcodeFilter.h"

namespace vision {

namespace {
bool gone(uint32_t lastMs, uint32_t nowMs, uint32_t goneMs) {
    return static_cast<int32_t>(nowMs - lastMs) >= static_cast<int32_t>(goneMs);
}
}  // namespace

uint64_t BarcodeFilter::hash(const char* s, size_t n) {
    uint64_t h = 0xcbf29ce484222325ull;   // FNV-1a 64
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint8_t>(s[i]);
        h *= 0x100000001b3ull;
    }
    return h;
}

bool BarcodeFilter::seen(const BarcodeRead& r, uint32_t nowMs, uint32_t goneMs) {
    const uint64_t h = hash(r.text, r.len);
    Entry* free = nullptr;
    Entry* oldest = nullptr;
    for (Entry& e : slots_) {
        if (e.used && gone(e.lastMs, nowMs, goneMs)) e.used = false;
        if (!e.used) {
            if (free == nullptr) free = &e;
            continue;
        }
        if (e.format == r.format && e.len == r.len && e.hash == h) {
            e.lastMs = nowMs;
            return false;
        }
        if (oldest == nullptr || static_cast<int32_t>(e.lastMs - oldest->lastMs) < 0) oldest = &e;
    }
    Entry* e = free ? free : oldest;
    e->used = true;
    e->format = r.format;
    e->len = r.len;
    e->hash = h;
    e->lastMs = nowMs;
    return true;
}

void BarcodeFilter::clear() {
    for (Entry& e : slots_) e.used = false;
}

size_t BarcodeFilter::inView(uint32_t nowMs, uint32_t goneMs) const {
    size_t n = 0;
    for (const Entry& e : slots_)
        if (e.used && !gone(e.lastMs, nowMs, goneMs)) ++n;
    return n;
}

}  // namespace vision
