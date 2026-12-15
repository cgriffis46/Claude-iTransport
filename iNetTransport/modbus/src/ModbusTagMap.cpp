#include "ModbusTagMap.h"
#include <math.h>
#include <string.h>

namespace mbtcp {

static bool isBitTable(Table t) { return t == Table::Coils || t == Table::DiscreteInputs; }

ModbusTagMap::ModbusTagMap(idisplay::iTagSource& source, const TagEntry* entries, uint16_t count,
                           bool highWordFirst)
    : source_(source), entries_(entries), count_(count), highWordFirst_(highWordFirst) {
    for (uint16_t i = 0; i < kMaxEntries; ++i) handles_[i].store(-2, std::memory_order_relaxed);
}

ModbusTagMap::Check ModbusTagMap::check(uint16_t* badIndex) const {
    auto bad = [&](uint16_t i, Check c) {
        if (badIndex) *badIndex = i;
        return c;
    };
    if (count_ > kMaxEntries) return bad(kMaxEntries, Check::TooMany);
    for (uint16_t i = 0; i < count_; ++i) {
        const TagEntry& e = entries_[i];
        if (e.tag == nullptr || e.tag[0] == 0) return bad(i, Check::NoName);
        if (isBitTable(e.table) && e.type != TagType::Bool) return bad(i, Check::BadType);
        if (e.type != TagType::Bool && (e.scale == 0 || !isfinite(e.scale))) return bad(i, Check::BadScale);
        const uint8_t w = isBitTable(e.table) ? 1 : width(e.type);
        if (static_cast<uint32_t>(e.address) + w > 0x10000u) return bad(i, Check::PastEnd);
        for (uint16_t j = 0; j < i; ++j) {
            const TagEntry& o = entries_[j];
            if (o.table != e.table) continue;
            const uint8_t ow = isBitTable(o.table) ? 1 : width(o.type);
            const uint32_t a0 = e.address, a1 = a0 + w, b0 = o.address, b1 = b0 + ow;
            if (a0 < b1 && b0 < a1) return bad(i, Check::Overlap);
        }
    }
    return Check::Ok;
}

int32_t ModbusTagMap::lookup(Table table, uint16_t address) const {
    const uint16_t n = count_ > kMaxEntries ? kMaxEntries : count_;
    for (uint16_t i = 0; i < n; ++i) {
        const TagEntry& e = entries_[i];
        if (e.table != table) continue;
        const uint8_t w = isBitTable(table) ? 1 : width(e.type);
        if (address >= e.address && static_cast<uint32_t>(address) < static_cast<uint32_t>(e.address) + w) {
            return i;
        }
    }
    return -1;
}

bool ModbusTagMap::value(uint16_t index, idisplay::xTagValue& out) {
    int32_t h = handles_[index].load(std::memory_order_relaxed);
    if (h < 0) {
        h = source_.find(entries_[index].tag);
        if (h < 0) return false;
        handles_[index].store(h, std::memory_order_relaxed);
    }
    if (!source_.read(h, out)) return false;
    return out.kind != idisplay::xTagValue::Kind::None;
}

// x rounded half away from zero, if it fits [lo, hi].
static bool toInt(double x, double lo, double hi, int64_t& out) {
    if (!isfinite(x)) return false;
    const double r = x < 0 ? -floor(-x + 0.5) : floor(x + 0.5);
    if (r < lo || r > hi) return false;
    out = static_cast<int64_t>(r);
    return true;
}

uint8_t ModbusTagMap::encode(uint16_t index, uint16_t words[2]) {
    const TagEntry& e = entries_[index];
    idisplay::xTagValue v;
    if (!value(index, v)) return kServerDeviceFailure;
    const bool isBool = v.kind == idisplay::xTagValue::Kind::Bool;
    if (e.type == TagType::Bool) {
        words[0] = (isBool ? v.b : v.number != 0) ? 1 : 0;
        return kOk;
    }
    const double x = (isBool ? (v.b ? 1.0 : 0.0) : v.number) * e.scale;
    int64_t n = 0;
    uint32_t raw = 0;
    switch (e.type) {
    case TagType::Int16:
        if (!toInt(x, -32768.0, 32767.0, n)) return kServerDeviceFailure;
        words[0] = static_cast<uint16_t>(static_cast<int16_t>(n));
        return kOk;
    case TagType::UInt16:
        if (!toInt(x, 0.0, 65535.0, n)) return kServerDeviceFailure;
        words[0] = static_cast<uint16_t>(n);
        return kOk;
    case TagType::Int32:
        if (!toInt(x, -2147483648.0, 2147483647.0, n)) return kServerDeviceFailure;
        raw = static_cast<uint32_t>(static_cast<int32_t>(n));
        break;
    case TagType::UInt32:
        if (!toInt(x, 0.0, 4294967295.0, n)) return kServerDeviceFailure;
        raw = static_cast<uint32_t>(n);
        break;
    case TagType::Float32: {
        // NaN (no reading) goes as NaN; infinities and values past float's
        // range are refused rather than sent as infinity.
        if (isinf(x) || (isfinite(x) && fabs(x) > 3.4028234663852886e38)) return kServerDeviceFailure;
        const float f = static_cast<float>(x);
        memcpy(&raw, &f, 4);
        break;
    }
    default:
        return kServerDeviceFailure;
    }
    const uint16_t hi = static_cast<uint16_t>(raw >> 16), lo = static_cast<uint16_t>(raw);
    words[0] = highWordFirst_ ? hi : lo;
    words[1] = highWordFirst_ ? lo : hi;
    return kOk;
}

uint8_t ModbusTagMap::readBits(Table table, uint16_t address, uint16_t count, uint8_t* out) {
    if (!isBitTable(table)) return kIllegalDataAddress;
    // All addresses mapped before any tag is read: 02 takes precedence.
    for (uint32_t i = 0; i < count; ++i) {
        if (lookup(table, static_cast<uint16_t>(address + i)) < 0) return kIllegalDataAddress;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const int32_t e = lookup(table, static_cast<uint16_t>(address + i));
        uint16_t w[2];
        const uint8_t code = encode(static_cast<uint16_t>(e), w);
        if (code != kOk) return code;
        const uint8_t mask = static_cast<uint8_t>(1u << (i % 8));
        if (w[0]) out[i / 8] |= mask;
        else out[i / 8] &= static_cast<uint8_t>(~mask);
    }
    return kOk;
}

uint8_t ModbusTagMap::readRegisters(Table table, uint16_t address, uint16_t count, uint16_t* out) {
    if (isBitTable(table)) return kIllegalDataAddress;
    for (uint32_t i = 0; i < count; ++i) {
        if (lookup(table, static_cast<uint16_t>(address + i)) < 0) return kIllegalDataAddress;
    }
    int32_t last = -1;   // the entry whose words are in w: a two-register tag is read once
    uint16_t w[2] = {0, 0};
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t a = static_cast<uint16_t>(address + i);
        const int32_t e = lookup(table, a);
        if (e != last) {
            const uint8_t code = encode(static_cast<uint16_t>(e), w);
            if (code != kOk) return code;
            last = e;
        }
        out[i] = w[a - entries_[e].address];
    }
    return kOk;
}

} // namespace mbtcp
