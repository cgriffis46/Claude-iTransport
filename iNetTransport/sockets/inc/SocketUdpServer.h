#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "NetTypes.h"
#include "iUdpResponder.h"

// Any iUdpResponder (CaptiveDns, NtpServer) on a UDP socket of a BSD
// socket API: lwIP's (INET_SOCKETS_LWIP: an ESP32, an STM32F207) or the
// operating system's. What a W5500 does with w5500_param_t::responder, for
// a device whose TCP/IP stack is a host one.
//
//     static CaptiveDns dns(IpAddress(192, 168, 4, 1));
//     static SocketUdpServer dnsServer(dns);
//     dnsServer.begin(IpAddress(192, 168, 4, 1), CaptiveDns::kPort);   // the AP's address only
//     thread: for (;;) dnsServer.pump(500);
//
// Bound to one address (the access point's, so only clients there are
// answered; IpAddress() for every interface) and port. pump() waits up to
// timeoutMs for a datagram (select(), never a busy loop), answers it in
// place, sends the reply back where it came from, and returns; a thread
// calls it again and again. A reply that can't be sent is dropped (UDP:
// the client asks again). end() closes the socket from any thread; a
// pump() in progress returns at its timeout.
class SocketUdpServer {
public:
    static constexpr size_t kBuffer = 512;   // a classic DNS message, an NTP packet with room

    explicit SocketUdpServer(iUdpResponder& responder) : r_(responder) {}
    ~SocketUdpServer() { end(); }
    SocketUdpServer(const SocketUdpServer&) = delete;
    SocketUdpServer& operator=(const SocketUdpServer&) = delete;

    // false: no socket, or the address/port can't be bound (in use, or the
    // address isn't this host's: the AP isn't up yet).
    bool begin(const IpAddress& local, uint16_t port);
    void end();
    bool running() const { return fd_.load() >= 0; }
    uint16_t port() const { return port_; }   // as bound (port 0 asked: the one given)

    // Waits up to timeoutMs for one request and answers it. true if a
    // datagram was handled (answered or not). With no socket, sleeps
    // nothing and returns false at once: the caller's loop must wait some
    // other way then (it's the owner's thread, not this class's).
    bool pump(uint32_t timeoutMs, uint32_t nowMs = 0);

    struct Stats { uint32_t received, sent, sendFailures, errors; };
    Stats stats() const {
        return Stats{received_.load(), sent_.load(), sendFailures_.load(), errors_.load()};
    }

private:
    iUdpResponder&        r_;
    std::atomic<int>      fd_{-1};
    uint16_t              port_ = 0;
    uint8_t               buf_[kBuffer];
    std::atomic<uint32_t> received_{0}, sent_{0}, sendFailures_{0}, errors_{0};
};
