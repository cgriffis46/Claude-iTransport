/*
 * NtpServer_test.cpp
 *
 * Host test for NtpServer: requests made by this repository's own
 * SntpClient (and by hand), replies checked field by field and taken
 * back by the SntpClient. A simulated clock; no network.
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -I../../inc NtpServer_test.cpp \
 *       ../src/NtpServer.cpp ../src/SntpClient.cpp -o NtpServer_test
 */

#include <cstdio>
#include <cstring>
#include <vector>
#include "NtpServer.h"
#include "SntpClient.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static uint32_t be32(const uint8_t* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | p[3];
}
static uint64_t be64(const uint8_t* p) { return (static_cast<uint64_t>(be32(p)) << 32) | be32(p + 4); }

// A clock the test sets; each read moves it on by `step` (NTP units), as
// time passes between the receive and the transmit timestamps.
struct TestClock : NtpServer::Clock {
    uint64_t t = 0;
    uint64_t step = 0;
    bool ok = true;
    int reads = 0;
    bool ntpNow(uint64_t* out) override {
        ++reads;
        if (!ok) return false;
        *out = t;
        t += step;
        return true;
    }
};

// A client request by hand: version, mode, transmit timestamp.
static std::vector<uint8_t> request(uint8_t version, uint8_t mode, uint64_t xmt, size_t len = 48) {
    std::vector<uint8_t> v(len, 0);
    v[0] = static_cast<uint8_t>((version << 3) | mode);
    v[2] = 6;	// poll 64 s
    for (int i = 0; i < 8; ++i) v[40 + i] = static_cast<uint8_t>(xmt >> (56 - 8 * i));
    return v;
}

int main() {
    const IpAddress client(192, 168, 1, 20);
    // 2026-10-12 12:00:00.250 UTC
    const uint32_t unixNow = 1791806400u;
    const uint64_t t0 = NtpServer::fromUnix(unixNow, 0x40000000u);

    std::printf("helpers\n");
    {
        check(NtpServer::refIdAscii("GPS") == 0x47505300u, "refId \"GPS\" is 47 50 53 00");
        check(NtpServer::refIdIp(IpAddress(10, 1, 2, 3)) == 0x0A010203u, "refId of 10.1.2.3");
        check(NtpServer::shortFormat(1000000) == 0x00010000u && NtpServer::shortFormat(500) == 33,
              "short format: 1 s is 0x00010000, 500 us is 33/65536");
        check((NtpServer::fromUnix(0, 0) >> 32) == NtpServer::kNtpToUnix, "Unix 0 is NTP 2208988800");
        check(SntpClient::ntpToUnixMs(static_cast<uint32_t>(t0 >> 32), static_cast<uint32_t>(t0)) ==
              uint64_t(unixNow) * 1000 + 250, "fromUnix agrees with SntpClient's conversion");
    }

    std::printf("not synchronised yet\n");
    {
        TestClock clock; clock.t = t0;
        NtpServer srv(clock, -12);
        auto q = request(4, 3, 0x1122334455667788ull);
        std::vector<uint8_t> buf(q); buf.resize(1024);
        const size_t n = srv.respond(client, 50000, buf.data(), 48, buf.size(), 0);
        check(n == 48, "still answered, 48 bytes");
        check((buf[0] >> 6) == 3 && buf[1] == 16 && be32(buf.data() + 12) == NtpServer::refIdAscii("INIT"),
              "leap indicator 3, stratum 16, refId INIT");
        check(!srv.synchronized(), "synchronized() false");

        // An SNTP client won't take it.
        SntpClient c;
        c.begin(IpAddress(192, 168, 1, 2), 1234, 0);
        uint8_t p[48];
        SntpClient::Action a = c.poll(0, p, sizeof p);
        std::vector<uint8_t> b(p, p + a.len); b.resize(1024);
        const size_t m = srv.respond(client, 123, b.data(), a.len, b.size(), 0);
        a = c.receive(b.data(), m, 5);
        check(a.event != SntpClient::Event::Synced, "SntpClient refuses an unsynchronised server's time");
    }

    std::printf("synchronised to GPS\n");
    {
        TestClock clock; clock.t = t0; clock.step = 0x10000;   // ~15 us per read
        NtpServer srv(clock, -12, 20);
        srv.setReference(1, NtpServer::refIdAscii("GPS"), t0 - (uint64_t(100) << 32), 0, 100000);  // set 100 s ago
        check(srv.synchronized(), "synchronized() true");

        const uint64_t xmt = 0xDEADBEEF01234567ull;
        auto q = request(4, 3, xmt);
        std::vector<uint8_t> buf(q); buf.resize(1024);
        const size_t n = srv.respond(client, 50000, buf.data(), 48, buf.size(), 0);
        check(n == 48, "48 byte reply");
        check(buf[0] == ((0 << 6) | (4 << 3) | 4), "leap 0, version 4, mode 4 (server)");
        check(buf[1] == 1 && buf[2] == 6 && static_cast<int8_t>(buf[3]) == -12, "stratum 1, the client's poll, precision -12");
        check(be32(buf.data() + 12) == NtpServer::refIdAscii("GPS"), "refId GPS");
        check(be64(buf.data() + 16) == t0 - (uint64_t(100) << 32), "reference timestamp: when the clock was set");
        check(be64(buf.data() + 24) == xmt, "originate: the client's transmit timestamp, echoed");
        check(be64(buf.data() + 32) == t0, "receive timestamp: the clock when the request was handed over");
        check(be64(buf.data() + 40) == t0 + 0x10000, "transmit timestamp: read again, just before the reply");
        check(be32(buf.data() + 4) == 0, "root delay 0");
        // 100 ms + 100 s x 20 ppm = 102 ms
        check(be32(buf.data() + 8) == NtpServer::shortFormat(102000), "root dispersion grows: 100 ms + 100 s x 20 ppm");

        // Version 3 asks get version 3 answers.
        auto q3 = request(3, 3, 1);
        std::vector<uint8_t> b3(q3); b3.resize(1024);
        srv.respond(client, 123, b3.data(), 48, b3.size(), 0);
        check(((b3[0] >> 3) & 7) == 3 && (b3[0] & 7) == 4, "version 3 request: version 3 reply");
    }

    std::printf("round trip with SntpClient\n");
    {
        TestClock clock; clock.t = t0; clock.step = 0;
        NtpServer srv(clock, -12);
        srv.setReference(1, NtpServer::refIdAscii("GPS"), t0, 0, 1000);
        SntpClient c;
        check(c.begin(IpAddress(192, 168, 1, 2), 0xC0FFEE, 1000), "client begins");
        uint8_t p[48];
        SntpClient::Action a = c.poll(1000, p, sizeof p);
        check(a.len == 48 && a.dst == IpAddress(192, 168, 1, 2), "client request, 48 bytes");
        std::vector<uint8_t> b(p, p + a.len); b.resize(1024);
        const size_t n = srv.respond(client, 123, b.data(), a.len, b.size(), 1005);
        a = c.receive(b.data(), n, 1010);   // 10 ms round trip
        check(a.event == SntpClient::Event::Synced, "client synchronised");
        // The server's time t0 was at the round trip's midpoint (1005): +5 ms at 1010.
        check(c.unixMs() == uint64_t(unixNow) * 1000 + 250 + 5 && c.atMs() == 1010 && c.stratum() == 1,
              "client's time is the server's, corrected by half the round trip");
    }

    std::printf("requests not answered\n");
    {
        TestClock clock; clock.t = t0;
        NtpServer srv(clock, -12);
        srv.setReference(1, NtpServer::refIdAscii("GPS"), t0, 0, 1000);
        std::vector<uint8_t> b;
        auto ask = [&](std::vector<uint8_t> q, size_t len) {
            b = q; b.resize(1024);
            return srv.respond(client, 123, b.data(), len, b.size(), 0);
        };
        check(ask(request(4, 6, 1), 48) == 0, "mode 6 (control): nothing, no amplification");
        check(ask(request(2, 7, 1), 48) == 0, "mode 7 (private, monlist): nothing");
        check(ask(request(4, 4, 1), 48) == 0, "mode 4 (a server's reply): nothing");
        check(ask(request(4, 1, 1), 48) == 0, "mode 1 (symmetric active): nothing");
        check(ask(request(0, 3, 1), 48) == 0 && ask(request(5, 3, 1), 48) == 0, "versions 0 and 5: nothing");
        check(ask(request(4, 3, 1), 47) == 0, "47 bytes: nothing");
        check(ask(request(4, 3, 1, 68), 68) == 48, "with a 20 byte MAC: answered, 48 bytes");
        b = request(4, 3, 1);
        check(srv.respond(client, 123, b.data(), 48, 47, 0) == 0, "no room for a reply: nothing");
        clock.ok = false;
        check(ask(request(4, 3, 1), 48) == 0, "clock unreadable: nothing");
        const NtpServer::Stats st = srv.stats();
        check(st.requests == 10 && st.replies == 1 && st.ignored == 9, "stats: 10 requests, 1 reply, 9 ignored");
    }

    std::printf("set unsynchronised again\n");
    {
        TestClock clock; clock.t = t0;
        NtpServer srv(clock);
        srv.setReference(2, NtpServer::refIdIp(IpAddress(162, 159, 200, 1)), t0, 30000, 5000);
        auto q = request(4, 3, 1);
        std::vector<uint8_t> b(q); b.resize(1024);
        srv.respond(client, 123, b.data(), 48, b.size(), 0);
        check(b[1] == 2 && be32(b.data() + 12) == 0xA29FC801u && be32(b.data() + 4) == NtpServer::shortFormat(30000),
              "stratum 2 from an NTP server: its address as refId, the root delay");
        srv.setUnsynchronized();
        b = q; b.resize(1024);
        srv.respond(client, 123, b.data(), 48, b.size(), 0);
        check((b[0] >> 6) == 3 && b[1] == 16 && !srv.synchronized(), "then leap 3, stratum 16");
        srv.setReference(0, 0, t0, 0, 0);
        b = q; b.resize(1024);
        srv.respond(client, 123, b.data(), 48, b.size(), 0);
        check(b[1] == 1, "stratum 0 asked for is taken as 1 (0 is kiss-o'-death)");
    }

    std::printf("across NTP's 2036 rollover\n");
    {
        // 2036-02-07 06:28:16 is NTP second 2^32, which wraps to 0.
        TestClock clock; clock.t = (uint64_t(5) << 32);          // 5 s after the wrap
        NtpServer srv(clock, -12, 20);
        srv.setReference(1, NtpServer::refIdAscii("GPS"), uint64_t(0xFFFFFFFFu - 4) << 32, 0, 0);  // set 10 s earlier
        auto q = request(4, 3, 1);
        std::vector<uint8_t> b(q); b.resize(1024);
        srv.respond(client, 123, b.data(), 48, b.size(), 0);
        check(be32(b.data() + 8) == NtpServer::shortFormat(10 * 20), "age 10 s across the wrap: dispersion 200 us");
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
