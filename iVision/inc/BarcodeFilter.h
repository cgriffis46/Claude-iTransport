#pragma once
#include <cstddef>
#include <cstdint>
#include "VisionTypes.h"

namespace vision {

// Remembers the barcodes in view, so a label that stays in front of the
// camera for many frames is reported once. A code is "in view" from the
// frame it is first read until goneMs pass without reading it again; read
// after that, it is new again. Codes are told apart by format, length and
// a 64-bit FNV-1a hash of the text (two different texts of the same format
// and length with the same hash would be taken for one: about 1 in 2^64).
//
// kSlots codes at once; when full, the one seen longest ago is forgotten.
// Times are a millisecond counter that may wrap (signed differences, up to
// 24.8 days apart). Pure logic, one thread, C++14.
class BarcodeFilter {
public:
    static constexpr size_t kSlots = 16;

    // true: r is new (report it); false: it was already in view (its time
    // is refreshed).
    bool seen(const BarcodeRead& r, uint32_t nowMs, uint32_t goneMs);

    void   clear();
    size_t inView(uint32_t nowMs, uint32_t goneMs) const;

    static uint64_t hash(const char* s, size_t n);

private:
    struct Entry {
        bool          used = false;
        BarcodeFormat format = BarcodeFormat::None;
        uint16_t      len = 0;
        uint64_t      hash = 0;
        uint32_t      lastMs = 0;
    };
    Entry slots_[kSlots];
};

}  // namespace vision
