/*
 * CaptiveDns_test.cpp
 *
 * Host test for CaptiveDns: queries built by hand (every type, malformed
 * names, responses, other opcodes, EDNS), by this repository's own
 * DnsClient, and by glibc's resolver (libresolv's res_nquery and
 * ns_parserr, an outside implementation of RFC 1035) talking to the
 * responder over a real UDP socket on 127.0.0.1.
 *
 *   g++ -std=c++17 -Wall -Wextra -I../inc -I../../inc CaptiveDns_test.cpp ../src/CaptiveDns.cpp \
 *       ../src/DnsClient.cpp -lresolv -lpthread -o CaptiveDns_test
 */

#include <arpa/inet.h>
#include <arpa/nameser.h>
#include <netdb.h>
#include <netinet/in.h>
#include <resolv.h>
#include <sys/socket.h>
#include <unistd.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "CaptiveDns.h"
#include "DnsClient.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
static uint32_t be32(const uint8_t* p) { return (static_cast<uint32_t>(be16(p)) << 16) | be16(p + 2); }

static const IpAddress kPortal(192, 168, 4, 1);
static const IpAddress kClient(192, 168, 4, 2);

// A query: header (id, flags, qdcount, ancount 0, nscount 0, arcount),
// then the name in labels, type and class.
static std::vector<uint8_t> query(const char* name, uint16_t type, uint16_t cls = 1, uint16_t id = 0x1234,
                                  uint16_t flags = 0x0100, uint16_t qd = 1, uint16_t ar = 0) {
    std::vector<uint8_t> q = {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id),
                              static_cast<uint8_t>(flags >> 8), static_cast<uint8_t>(flags),
                              static_cast<uint8_t>(qd >> 8), static_cast<uint8_t>(qd), 0, 0, 0, 0,
                              static_cast<uint8_t>(ar >> 8), static_cast<uint8_t>(ar)};
    const char* p = name;
    while (*p) {
        const char* dot = std::strchr(p, '.');
        const size_t l = dot ? static_cast<size_t>(dot - p) : std::strlen(p);
        q.push_back(static_cast<uint8_t>(l));
        q.insert(q.end(), p, p + l);
        p += l;
        if (*p == '.') ++p;
    }
    q.push_back(0);
    q.push_back(static_cast<uint8_t>(type >> 8)); q.push_back(static_cast<uint8_t>(type));
    q.push_back(static_cast<uint8_t>(cls >> 8));  q.push_back(static_cast<uint8_t>(cls));
    return q;
}

static size_t ask(CaptiveDns& d, std::vector<uint8_t>& q, size_t cap = 512) {
    const size_t len = q.size();
    q.resize(cap > len ? cap : len);
    const size_t n = d.respond(kClient, 5353, q.data(), len, cap, 0);
    return n;
}

static void testAnswers() {
    std::printf("answers\n");
    CaptiveDns dns(kPortal, 10);
    std::vector<uint8_t> q = query("connectivitycheck.gstatic.com", 1);
    const size_t qlen = q.size();
    const std::vector<uint8_t> asked = q;
    size_t n = ask(dns, q);
    check(n == qlen + 16, "A: the question and one 16 byte answer");
    check(be16(&q[0]) == 0x1234, "the query's ID");
    check(be16(&q[2]) == 0x8500, "QR, AA, RD copied, NOERROR");
    check(be16(&q[4]) == 1 && be16(&q[6]) == 1 && be16(&q[8]) == 0 && be16(&q[10]) == 0, "1 question, 1 answer");
    check(std::memcmp(&q[12], &asked[12], qlen - 12) == 0, "the question carried back as it came");
    const uint8_t* a = &q[qlen];
    check(be16(a) == 0xC00C && be16(a + 2) == 1 && be16(a + 4) == 1, "name pointer to the question, type A, class IN");
    check(be32(a + 6) == 10 && be16(a + 10) == 4, "TTL 10 s, 4 bytes");
    check(a[12] == 192 && a[13] == 168 && a[14] == 4 && a[15] == 1, "the portal's address");

    q = query("captive.apple.com", 255);
    n = ask(dns, q);
    check(n > 16 && be16(&q[6]) == 1 && q[n - 1] == 1, "ANY: answered with the address");

    q = query("example.com", 28);          // AAAA
    const size_t aaaaLen = q.size();
    n = ask(dns, q);
    check(n == aaaaLen && be16(&q[2]) == 0x8500 && be16(&q[6]) == 0, "AAAA: no data, no error");
    q = query("example.com", 65);          // HTTPS
    n = ask(dns, q);
    check(be16(&q[6]) == 0 && (be16(&q[2]) & 0xF) == 0, "HTTPS record: no data");

    q = query("example.com", 1, 255);
    n = ask(dns, q);
    check(be16(&q[6]) == 1, "class ANY: answered");
    q = query("example.com", 1, 3);        // CHAOS
    n = ask(dns, q);
    check(n > 12 && (be16(&q[2]) & 0xF) == 4 && be16(&q[6]) == 0, "class CH: NOTIMP");

    q = query("example.com", 1, 1, 0x4321, 0x0000);
    ask(dns, q);
    check(be16(&q[0]) == 0x4321 && be16(&q[2]) == 0x8400, "RD clear stays clear");

    q = query("", 1);                      // the root
    n = ask(dns, q);
    check(n == 12 + 1 + 4 + 16 && be16(&q[6]) == 1, "the root name: answered");

    // EDNS: an OPT record in the additional section is dropped.
    q = query("example.com", 1, 1, 7, 0x0100, 1, 1);
    const size_t base = q.size();
    const uint8_t opt[] = {0, 0, 41, 0x10, 0, 0, 0, 0, 0, 0, 0};
    q.insert(q.end(), opt, opt + sizeof opt);
    n = ask(dns, q);
    check(n == base + 16 && be16(&q[10]) == 0, "EDNS OPT dropped: arcount 0, answer after the question");

    dns.setAddress(IpAddress(10, 0, 0, 7));
    q = query("a.b", 1);
    n = ask(dns, q);
    check(q[n - 4] == 10 && q[n - 1] == 7, "setAddress() takes effect");
    check(dns.address().b[0] == 10 && dns.address().b[3] == 7, "address() reads it back");
}

static void testRefused() {
    std::printf("ignored and refused\n");
    CaptiveDns dns(kPortal);
    std::vector<uint8_t> q = query("example.com", 1, 1, 1, 0x8180);
    check(ask(dns, q) == 0, "a response (QR set): nothing, so two servers can't loop");
    q = query("example.com", 1);
    q.resize(11);
    check(dns.respond(kClient, 1, q.data(), 11, 512, 0) == 0, "shorter than a header: nothing");

    q = query("example.com", 1, 1, 9, 0x2100);   // opcode 4 (NOTIFY)
    size_t n = ask(dns, q);
    check(n == 12 && (be16(&q[2]) & 0xF) == 4 && (be16(&q[2]) >> 11 & 0xF) == 4 && be16(&q[4]) == 0,
          "another opcode: NOTIMP, header only, opcode kept");
    q = query("example.com", 1, 1, 9, 0x0100, 2);
    n = ask(dns, q);
    check(n == 12 && (be16(&q[2]) & 0xF) == 1, "two questions: FORMERR");
    q = query("example.com", 1, 1, 9, 0x0100, 0);
    n = ask(dns, q);
    check(n == 12 && (be16(&q[2]) & 0xF) == 1, "no question: FORMERR");

    // Names that can't be read.
    q = query("example.com", 1);
    std::vector<uint8_t> cut(q.begin(), q.end() - 3);
    check(dns.respond(kClient, 1, cut.data(), cut.size(), 512, 0) == 0, "QTYPE/QCLASS cut off: nothing");
    std::vector<uint8_t> run(q.begin(), q.begin() + 14);       // a label length pointing past the end
    check(dns.respond(kClient, 1, run.data(), run.size(), 512, 0) == 0, "a label past the end: nothing");
    q = query("x", 1);
    q[12] = 0xC0; q[13] = 0x0C;                                // a pointer in the question
    check(ask(dns, q) == 0, "a compression pointer in the question: nothing");
    std::string l64(64, 'a');
    q = query(l64.c_str(), 1);
    check(ask(dns, q) == 0, "a 64 byte label: nothing");
    std::string l63(63, 'a');
    q = query(l63.c_str(), 1);
    check(ask(dns, q) > 0, "a 63 byte label: answered");
    // 255 bytes in wire format at most: four labels of 63 (256) is too long,
    // three of 63 and one of 61 (254 + root = 255) is the limit.
    std::string n256 = l63 + "." + l63 + "." + l63 + "." + l63;
    std::string n255 = l63 + "." + l63 + "." + l63 + "." + std::string(61, 'b');
    q = query(n256.c_str(), 1);
    check(ask(dns, q) == 0, "a 257 byte name: nothing");
    q = query(n255.c_str(), 1);
    check(ask(dns, q) > 0, "a 255 byte name: answered");
    std::string n256b = l63 + "." + l63 + "." + l63 + "." + std::string(62, 'b');
    q = query(n256b.c_str(), 1);
    check(ask(dns, q) == 0, "a 256 byte name: nothing");

    // No room for the answer.
    q = query("example.com", 1);
    const size_t len = q.size();
    check(dns.respond(kClient, 1, q.data(), len, len + 15, 0) == 0, "cap one short of the answer: nothing");
    check(dns.respond(kClient, 1, nullptr, 0, 512, 0) == 0, "no buffer: nothing");

    const CaptiveDns::Stats s = dns.stats();
    check(s.queries == 15 && s.refused == 3 && s.answered == 2, "stats counted");
    check(s.ignored == 10, "and the ignored ones");
}

static void testOwnClient() {
    std::printf("this repository's DnsClient\n");
    CaptiveDns dns(kPortal);
    DnsClient c;
    check(c.begin("neverssl.com", kPortal, 0xBEEF, 0), "lookup started");
    uint8_t buf[512];
    DnsClient::Action a = c.poll(0, buf, sizeof buf);
    check(a.len > 0, "query made");
    const size_t n = dns.respond(kClient, 40000, buf, a.len, sizeof buf, 0);
    a = c.receive(buf, n, 5);
    check(a.event == DnsClient::Event::Resolved, "resolved");
    check(c.address().b[0] == 192 && c.address().b[3] == 1, "to the portal");
}

// glibc's resolver against the responder on a real socket.
static void testLibresolv() {
    std::printf("glibc's resolver over UDP\n");
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    me.sin_port = 0;
    if (s < 0 || bind(s, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0) {
        check(false, "a socket on 127.0.0.1");
        return;
    }
    socklen_t ml = sizeof me;
    getsockname(s, reinterpret_cast<sockaddr*>(&me), &ml);
    timeval tv{0, 200000};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);

    CaptiveDns dns(kPortal, 30);
    std::atomic<bool> stop{false};
    std::thread server([&] {
        uint8_t buf[512];
        while (!stop) {
            sockaddr_in from{};
            socklen_t fl = sizeof from;
            const ssize_t r = recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &fl);
            if (r <= 0) continue;
            const size_t n = dns.respond(kClient, ntohs(from.sin_port), buf, static_cast<size_t>(r), sizeof buf, 0);
            if (n) sendto(s, buf, n, 0, reinterpret_cast<sockaddr*>(&from), fl);
        }
    });

    struct __res_state rs;
    std::memset(&rs, 0, sizeof rs);
    check(res_ninit(&rs) == 0, "res_ninit");
    rs.nscount = 1;
    rs.nsaddr_list[0] = me;
    rs.retry = 1;
    rs.retrans = 1;
    rs.options &= ~(RES_DNSRCH | RES_DEFNAMES);

    unsigned char ans[512];
    int len = res_nquery(&rs, "www.example.org", ns_c_in, ns_t_a, ans, sizeof ans);
    check(len > 0, "res_nquery A: an answer");
    ns_msg msg;
    if (len > 0 && ns_initparse(ans, len, &msg) == 0) {
        check(ns_msg_count(msg, ns_s_an) == 1, "ns_initparse: one answer");
        ns_rr rr;
        if (ns_parserr(&msg, ns_s_an, 0, &rr) == 0) {
            const unsigned char* d = ns_rr_rdata(rr);
            check(ns_rr_type(rr) == ns_t_a && ns_rr_rdlen(rr) == 4 && d[0] == 192 && d[1] == 168 && d[2] == 4 &&
                      d[3] == 1,
                  "ns_parserr: an A record for 192.168.4.1");
            check(ns_rr_ttl(rr) == 30, "TTL 30");
            check(std::strcmp(ns_rr_name(rr), "www.example.org") == 0, "the name through the pointer");
            check(ns_msg_getflag(msg, ns_f_aa) == 1 && ns_msg_getflag(msg, ns_f_rcode) == ns_r_noerror,
                  "authoritative, no error");
        } else {
            check(false, "ns_parserr");
        }
    } else {
        check(false, "ns_initparse");
    }
    len = res_nquery(&rs, "www.example.org", ns_c_in, ns_t_aaaa, ans, sizeof ans);
    // glibc returns the answer's length for NOERROR with no records; h_errno NO_DATA.
    if (len > 0 && ns_initparse(ans, len, &msg) == 0)
        check(ns_msg_count(msg, ns_s_an) == 0 && ns_msg_getflag(msg, ns_f_rcode) == ns_r_noerror,
              "res_nquery AAAA: no data, no error");
    else
        check(len < 0 && rs.res_h_errno == NO_DATA, "res_nquery AAAA: NO_DATA");
    res_nclose(&rs);
    stop = true;
    server.join();
    close(s);
}

int main() {
    testAnswers();
    testRefused();
    testOwnClient();
    testLibresolv();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
