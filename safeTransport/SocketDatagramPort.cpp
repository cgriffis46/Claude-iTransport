#include "SocketDatagramPort.h"
#include <cstring>
#include "NetSockets.h"

namespace {
// Byte by byte, so neither the host's nor lwIP's htonl() is needed:
// sin_addr and sin_port hold network order (big-endian) in memory.
netsock::SockAddrIn toSockAddr(uint32_t ip, uint16_t port) {
    netsock::SockAddrIn a;
    std::memset(&a, 0, sizeof a);   // also lwIP's sin_len and sin_zero
    a.sin_family = AF_INET;
    const uint8_t ipBytes[4] = {static_cast<uint8_t>(ip >> 24), static_cast<uint8_t>(ip >> 16),
                                static_cast<uint8_t>(ip >> 8), static_cast<uint8_t>(ip)};
    const uint8_t portBytes[2] = {static_cast<uint8_t>(port >> 8), static_cast<uint8_t>(port)};
    std::memcpy(&a.sin_addr, ipBytes, 4);
    std::memcpy(&a.sin_port, portBytes, 2);
    return a;
}
wsafe::Endpoint fromSockAddr(const netsock::SockAddrIn& a) {
    uint8_t ipBytes[4], portBytes[2];
    std::memcpy(ipBytes, &a.sin_addr, 4);
    std::memcpy(portBytes, &a.sin_port, 2);
    wsafe::Endpoint e;
    e.ip   = wsafe::ipv4(ipBytes[0], ipBytes[1], ipBytes[2], ipBytes[3]);
    e.port = static_cast<uint16_t>((portBytes[0] << 8) | portBytes[1]);
    return e;
}
}  // namespace

bool SocketDatagramPort::open(uint16_t localPort, uint32_t localIp) {
    close();
    const int fd = netsock::openSocket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    const netsock::SockAddrIn a = toSockAddr(localIp, localPort);
    if (netsock::bindTo(fd, a) != 0 || netsock::setNonBlocking(fd) != 0) {
        netsock::closeSocket(fd);
        return false;
    }
    fd_ = fd;
    return true;
}

void SocketDatagramPort::close() {
    if (fd_ >= 0) netsock::closeSocket(fd_);
    fd_ = -1;
}

uint16_t SocketDatagramPort::localPort() const {
    if (fd_ < 0) return 0;
    netsock::SockAddrIn a;
    std::memset(&a, 0, sizeof a);
    socklen_t len = sizeof a;
#if defined(INET_SOCKETS_LWIP)
    if (lwip_getsockname(fd_, reinterpret_cast<struct sockaddr*>(&a), &len) != 0) return 0;
#else
    if (::getsockname(fd_, reinterpret_cast<struct sockaddr*>(&a), &len) != 0) return 0;
#endif
    return fromSockAddr(a).port;
}

bool SocketDatagramPort::sendTo(const wsafe::Endpoint& to, const uint8_t* data, size_t len) {
    if (fd_ < 0) return false;
    const long n = netsock::sendTo(fd_, data, len, toSockAddr(to.ip, to.port));
    return n == static_cast<long>(len);
}

long SocketDatagramPort::receiveFrom(uint8_t* buf, size_t cap, wsafe::Endpoint& from) {
    if (fd_ < 0) return -1;
    netsock::SockAddrIn a;
    std::memset(&a, 0, sizeof a);
    const long n = netsock::recvFrom(fd_, buf, cap, a);
    if (n < 0) return netsock::wouldBlock(netsock::lastError()) ? 0 : -1;
    if (n == 0) return 0;   // an empty datagram: nothing to take
    from = fromSockAddr(a);
    return n;
}
