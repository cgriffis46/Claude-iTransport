#pragma once
#include "DatagramPort.h"

// iDatagramPort on a non-blocking BSD UDP socket, through iNetTransport's
// NetSockets.h: lwIP's socket API with INET_SOCKETS_LWIP (the F207 zone
// controller: CubeMX lwIP with FreeRTOS, LWIP_SOCKET 1), otherwise the
// operating system's (Linux, the tests). Needs iNetTransport/sockets/inc
// on the include path.
//
// On lwIP the receive queue per socket is DEFAULT_UDP_RECVMBOX_SIZE
// datagrams (lwipopts.h); a burst bigger than that is dropped by lwIP,
// which the safety protocol sees as lost frames.
class SocketDatagramPort : public wsafe::iDatagramPort {
public:
    SocketDatagramPort() = default;
    ~SocketDatagramPort() override { close(); }
    SocketDatagramPort(const SocketDatagramPort&) = delete;
    SocketDatagramPort& operator=(const SocketDatagramPort&) = delete;

    // Opens the socket on localPort (0: any free port) at localIp
    // (0: every interface). False if it can't.
    bool open(uint16_t localPort, uint32_t localIp = 0);
    void close();
    bool isOpen() const { return fd_ >= 0; }
    // The port it is bound to (0 if not open).
    uint16_t localPort() const;

    bool sendTo(const wsafe::Endpoint& to, const uint8_t* data, size_t len) override;
    long receiveFrom(uint8_t* buf, size_t cap, wsafe::Endpoint& from) override;

private:
    int fd_ = -1;
};
