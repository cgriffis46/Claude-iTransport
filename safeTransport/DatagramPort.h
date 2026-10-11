#pragma once
#include <cstddef>
#include <cstdint>

// A UDP socket as UdpSafetyLink sees it: send a datagram to an address,
// take the next one waiting, never block. SocketDatagramPort is the one
// on BSD sockets (lwIP's on the F207, or the operating system's); tests
// put a simulated network behind it.
namespace wsafe {

struct Endpoint {
    uint32_t ip = 0;     // IPv4, a.b.c.d as (a << 24) | (b << 16) | (c << 8) | d
    uint16_t port = 0;
    bool operator==(const Endpoint& o) const { return ip == o.ip && port == o.port; }
    bool operator!=(const Endpoint& o) const { return !(*this == o); }
};

constexpr uint32_t ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) |
           (static_cast<uint32_t>(c) << 8) | d;
}

class iDatagramPort {
public:
    virtual ~iDatagramPort() = default;
    // Queues one datagram. False if it couldn't (no buffer, no route).
    virtual bool sendTo(const Endpoint& to, const uint8_t* data, size_t len) = 0;
    // The next datagram waiting: its length (> 0), 0 if none is
    // waiting, < 0 on an error. One longer than cap is cut to cap; give
    // a buffer a byte longer than the longest datagram you accept, and
    // a cut one shows as too long.
    virtual long receiveFrom(uint8_t* buf, size_t cap, Endpoint& from) = 0;
};

}  // namespace wsafe
