// Host test for SocketUdpServer over the PC's sockets on 127.0.0.1:
// CaptiveDns answering this repository's DnsClient through it, the
// bounded wait (pump() returns at its timeout, never spins), a datagram
// the responder ignores, end() from another thread, binding an address
// that isn't this host's, and the counts.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include "CaptiveDns.h"
#include "DnsClient.h"
#include "NetSockets.h"
#include "SocketUdpServer.h"

using namespace std::chrono;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static netsock::SockAddrIn to(uint16_t port) {
    netsock::SockAddrIn a;
    std::memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return a;
}

// Counts calls; answers like CaptiveDns, or not at all.
struct Counting : iUdpResponder {
    CaptiveDns dns{IpAddress(192, 168, 4, 1)};
    std::atomic<int> calls{0};
    IpAddress lastFrom;
    uint16_t lastPort = 0;
    size_t respond(const IpAddress& from, uint16_t port, uint8_t* buf, size_t len, size_t cap, uint32_t now) override {
        ++calls;
        lastFrom = from;
        lastPort = port;
        return dns.respond(from, port, buf, len, cap, now);
    }
};

int main() {
    Counting resp;
    SocketUdpServer server(resp);
    check(!server.running() && !server.pump(1000), "not begun: pump() returns at once");
    check(server.begin(IpAddress(127, 0, 0, 1), 0) && server.running() && server.port() != 0,
          "bound to 127.0.0.1, a free port");
    SocketUdpServer other(resp);
    check(!other.begin(IpAddress(192, 0, 2, 1), 0), "an address that isn't this host's: refused (the AP not up yet)");

    std::printf("waiting\n");
    auto t0 = steady_clock::now();
    const bool got = server.pump(150);
    const long ms = static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
    check(!got && ms >= 140 && ms < 400, "nothing sent: pump() returns at its timeout");

    std::printf("a lookup through it\n");
    const int c = netsock::openSocket(AF_INET, SOCK_DGRAM, 0);
    DnsClient dns;
    dns.begin("connectivitycheck.gstatic.com", IpAddress(127, 0, 0, 1), 0x5151, 0);
    uint8_t q[DnsClient::kMaxQuery];
    DnsClient::Action a = dns.poll(0, q, sizeof q);
    netsock::sendTo(c, q, a.len, to(server.port()));
    check(server.pump(1000), "a datagram handled");
    netsock::SockAddrIn from;
    uint8_t rep[512];
    timeval tv{1, 0};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    const long n = netsock::recvFrom(c, rep, sizeof rep, from);
    check(n > 0 && ntohs(from.sin_port) == server.port(), "the reply came back from the server's port");
    a = dns.receive(rep, n > 0 ? static_cast<size_t>(n) : 0, 1);
    check(a.event == DnsClient::Event::Resolved && dns.address().b[0] == 192 && dns.address().b[3] == 1,
          "resolved to the portal");
    check(resp.lastFrom.b[0] == 127 && resp.lastFrom.b[3] == 1 && resp.lastPort != 0, "the responder saw the sender");

    std::printf("ignored\n");
    uint8_t junk[5] = {1, 2, 3, 4, 5};
    netsock::sendTo(c, junk, sizeof junk, to(server.port()));
    check(server.pump(1000) && resp.calls == 2, "a datagram the responder ignores: handled");
    tv = {0, 200000};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    check(netsock::recvFrom(c, rep, sizeof rep, from) < 0, "and nothing sent back");
    const SocketUdpServer::Stats s = server.stats();
    check(s.received == 2 && s.sent == 1 && s.sendFailures == 0 && s.errors == 0, "counted");

    std::printf("end() from another thread\n");
    std::atomic<long> waited{-1};
    std::thread t([&] {
        const auto s0 = steady_clock::now();
        server.pump(300);
        waited = static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - s0).count());
    });
    std::this_thread::sleep_for(milliseconds(50));
    server.end();
    t.join();
    check(!server.running() && waited >= 0 && waited < 600, "a pump() waiting returns by its timeout");
    check(!server.pump(1000), "after end(): returns at once");
    check(server.begin(IpAddress(), 0) && server.running(), "begin() again, every interface");
    server.end();
    netsock::closeSocket(c);
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
