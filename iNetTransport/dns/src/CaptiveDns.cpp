#include "CaptiveDns.h"
#include <cstring>

namespace {

// RFC 1035 4.1.1 and 3.2.2-3.2.5.
constexpr uint16_t kQr = 0x8000, kAa = 0x0400, kRd = 0x0100;
constexpr uint8_t  kOpcodeShift = 11;
constexpr uint16_t kRcodeFormErr = 1, kRcodeNotImp = 4;
constexpr uint16_t kTypeA = 1, kTypeAny = 255;
constexpr uint16_t kClassIn = 1, kClassAny = 255;

uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
void put16(uint8_t* p, uint16_t v) { p[0] = static_cast<uint8_t>(v >> 8); p[1] = static_cast<uint8_t>(v); }
void put32(uint8_t* p, uint32_t v) { put16(p, static_cast<uint16_t>(v >> 16)); put16(p + 2, static_cast<uint16_t>(v)); }

uint32_t pack(const IpAddress& a) {
    return (static_cast<uint32_t>(a.b[0]) << 24) | (static_cast<uint32_t>(a.b[1]) << 16) |
           (static_cast<uint32_t>(a.b[2]) << 8) | a.b[3];
}

}  // namespace

CaptiveDns::CaptiveDns(const IpAddress& portal, uint32_t ttlS) : addr_(pack(portal)), ttl_(ttlS) {}

void CaptiveDns::setAddress(const IpAddress& portal) { addr_.store(pack(portal), std::memory_order_release); }

IpAddress CaptiveDns::address() const {
    const uint32_t v = addr_.load(std::memory_order_acquire);
    return IpAddress(static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8),
                     static_cast<uint8_t>(v));
}

size_t CaptiveDns::questionEnd(const uint8_t* buf, size_t len) {
    size_t i = kHeader;
    size_t nameLen = 0;
    for (;;) {
        if (i >= len) return 0;
        const uint8_t l = buf[i];
        if (l == 0) { ++i; ++nameLen; break; }
        if (l > kMaxLabel) return 0;            // 0xC0 pointers and the reserved 0x40/0x80 forms too
        nameLen += 1u + l;
        if (nameLen + 1 > kMaxName) return 0;    // with the root label still to come
        i += 1u + l;
    }
    if (i + 4 > len) return 0;                   // QTYPE, QCLASS
    return i + 4;
}

size_t CaptiveDns::respond(const IpAddress&, uint16_t, uint8_t* buf, size_t len, size_t cap, uint32_t) {
    queries_.fetch_add(1, std::memory_order_relaxed);
    if (buf == nullptr || len < kHeader || cap < kHeader) return ignore();
    const uint16_t flags = get16(buf + 2);
    if (flags & kQr) return ignore();
    const uint16_t opcode = (flags >> kOpcodeShift) & 0xF;
    const uint16_t qd = get16(buf + 4);

    uint16_t rcode = 0;
    size_t   qEnd = 0;
    if (opcode != 0) {
        rcode = kRcodeNotImp;
    } else if (qd != 1) {
        rcode = kRcodeFormErr;
    } else {
        qEnd = questionEnd(buf, len);
        if (qEnd == 0) return ignore();
        const uint16_t qclass = get16(buf + qEnd - 2);
        if (qclass != kClassIn && qclass != kClassAny) rcode = kRcodeNotImp;
    }

    // An error: the header, and the question when it could be read.
    if (rcode != 0) {
        size_t n = kHeader;
        if (qd == 1 && opcode == 0 && qEnd != 0 && qEnd <= cap) n = qEnd;
        put16(buf + 2, static_cast<uint16_t>(kQr | (opcode << kOpcodeShift) | (flags & kRd) | rcode));
        put16(buf + 4, n > kHeader ? 1 : 0);
        put16(buf + 6, 0);
        put16(buf + 8, 0);
        put16(buf + 10, 0);
        refused_.fetch_add(1, std::memory_order_relaxed);
        return n;
    }

    const uint16_t qtype = get16(buf + qEnd - 4);
    const bool     withA = qtype == kTypeA || qtype == kTypeAny;
    const size_t   n = qEnd + (withA ? 16 : 0);
    if (n > cap) return ignore();

    put16(buf + 2, static_cast<uint16_t>(kQr | kAa | (flags & kRd)));
    put16(buf + 4, 1);
    put16(buf + 6, withA ? 1 : 0);
    put16(buf + 8, 0);
    put16(buf + 10, 0);
    if (!withA) {
        noData_.fetch_add(1, std::memory_order_relaxed);
        return n;
    }
    uint8_t* a = buf + qEnd;
    put16(a, 0xC000 | kHeader);          // the name: a pointer to the question's
    put16(a + 2, kTypeA);
    put16(a + 4, kClassIn);
    put32(a + 6, ttl_);
    put16(a + 10, 4);
    put32(a + 12, addr_.load(std::memory_order_acquire));
    answered_.fetch_add(1, std::memory_order_relaxed);
    return n;
}
