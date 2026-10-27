#include "SocketUdpServer.h"
#include <cstring>
#include "NetSockets.h"

namespace {

netsock::SockAddrIn sockAddr(const IpAddress& ip, uint16_t port) {
    netsock::SockAddrIn a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    std::memcpy(&a.sin_addr.s_addr, ip.b, 4);   // already network order
    return a;
}

}  // namespace

bool SocketUdpServer::begin(const IpAddress& local, uint16_t port) {
    end();
    const int fd = netsock::openSocket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    netsock::setReuseAddr(fd);
    if (netsock::bindTo(fd, sockAddr(local, port)) != 0) {
        netsock::closeSocket(fd);
        return false;
    }
    netsock::SockAddrIn bound;
    socklen_t len = sizeof bound;
#if defined(INET_SOCKETS_LWIP)
    const int got = lwip_getsockname(fd, reinterpret_cast<struct sockaddr*>(&bound), &len);
#else
    const int got = ::getsockname(fd, reinterpret_cast<struct sockaddr*>(&bound), &len);
#endif
    port_ = got == 0 ? ntohs(bound.sin_port) : port;
    netsock::setNonBlocking(fd);
    fd_.store(fd);
    return true;
}

void SocketUdpServer::end() {
    const int fd = fd_.exchange(-1);
    if (fd >= 0) netsock::closeSocket(fd);
}

bool SocketUdpServer::pump(uint32_t timeoutMs, uint32_t nowMs) {
    const int fd = fd_.load();
    if (fd < 0) return false;
    fd_set r;
    FD_ZERO(&r);
    FD_SET(fd, &r);
    const int ready = netsock::selectWait(fd + 1, &r, timeoutMs);
    if (ready <= 0 || !FD_ISSET(fd, &r) || fd_.load() != fd) return false;
    netsock::SockAddrIn from;
    std::memset(&from, 0, sizeof from);
    const long n = netsock::recvFrom(fd, buf_, sizeof buf_, from);
    if (n <= 0) {
        if (n < 0 && !netsock::wouldBlock(netsock::lastError())) ++errors_;
        return false;
    }
    ++received_;
    IpAddress src;
    std::memcpy(src.b, &from.sin_addr.s_addr, 4);
    const size_t reply = r_.respond(src, ntohs(from.sin_port), buf_, static_cast<size_t>(n), sizeof buf_, nowMs);
    if (reply > 0 && reply <= sizeof buf_) {
        if (netsock::sendTo(fd, buf_, reply, from) == static_cast<long>(reply)) ++sent_;
        else ++sendFailures_;
    }
    return true;
}
