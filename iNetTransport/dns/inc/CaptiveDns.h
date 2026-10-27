#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "NetTypes.h"
#include "iUdpResponder.h"

// The DNS server of a captive portal (RFC 1035 wire format) as pure
// logic: every name a client looks up resolves to the portal's own
// address, so whatever page a phone or laptop opens lands on the setup
// page. It is an iUdpResponder, run on UDP port 53 by whatever owns the
// socket (an ESP32 task on lwIP: hw/esp32's EspIdfCaptiveDns; a W5500:
// w5500_param_t::responder):
//
//     CaptiveDns dns(IpAddress(192, 168, 4, 1));
//     size_t n = dns.respond(from, port, buf, len, sizeof buf, now);   // send n bytes back, if any
//
// Answers:
//   - a standard query (opcode 0) with one question of class IN (or ANY)
//     for type A or ANY: one A record, the portal's address, TTL ttlS;
//   - the same for any other type (AAAA, HTTPS, MX...): no records and
//     no error ("no data"), so a client falls back to A rather than
//     treating the name as missing;
//   - anything else that is a well-formed query (another opcode, more or
//     fewer than one question, another class): NOTIMP or FORMERR, header
//     and question only.
// Nothing at all for responses (QR set: never answer an answer, so two
// such servers can't loop), datagrams shorter than a header, or a
// question that can't be read (a name running past the datagram, a
// compression pointer in the question, a label or name over RFC 1035's
// 63 / 255 bytes). The reply carries the question back as it came, the
// query's ID and RD bit, AA set, and nothing from the additional
// section (an EDNS OPT record is dropped; replies stay under 512 bytes,
// so none needs it).
//
// The reply is never much longer than the request (16 bytes of answer),
// so the server can't be used to amplify traffic.
//
// setAddress() may be called from any thread while respond() runs in
// another (a 32 bit atomic).
class CaptiveDns : public iUdpResponder {
public:
    static constexpr uint16_t kPort = 53;
    static constexpr size_t   kHeader = 12;
    static constexpr size_t   kMaxName = 255;     // RFC 1035 2.3.4, in wire format
    static constexpr size_t   kMaxLabel = 63;

    struct Stats {
        uint32_t queries;    // datagrams handed over
        uint32_t answered;   // with the address
        uint32_t noData;     // a type other than A or ANY
        uint32_t refused;    // NOTIMP / FORMERR sent
        uint32_t ignored;    // nothing sent
    };

    explicit CaptiveDns(const IpAddress& portal, uint32_t ttlS = 10);

    void setAddress(const IpAddress& portal);
    IpAddress address() const;

    // iUdpResponder
    size_t respond(const IpAddress& from, uint16_t fromPort, uint8_t* buf, size_t len, size_t cap,
                   uint32_t nowMs) override;

    Stats stats() const {
        Stats s;
        s.queries = queries_.load(std::memory_order_relaxed);
        s.answered = answered_.load(std::memory_order_relaxed);
        s.noData = noData_.load(std::memory_order_relaxed);
        s.refused = refused_.load(std::memory_order_relaxed);
        s.ignored = ignored_.load(std::memory_order_relaxed);
        return s;
    }

    // The question's end (offset of the byte after QCLASS) if a question
    // starts at buf[kHeader] and fits in len; 0 if not. Public for tests.
    static size_t questionEnd(const uint8_t* buf, size_t len);

private:
    size_t ignore() { ignored_.fetch_add(1, std::memory_order_relaxed); return 0; }

    std::atomic<uint32_t> addr_;           // the four bytes in IpAddress order, packed
    uint32_t              ttl_;
    std::atomic<uint32_t> queries_{0}, answered_{0}, noData_{0}, refused_{0}, ignored_{0};
};
