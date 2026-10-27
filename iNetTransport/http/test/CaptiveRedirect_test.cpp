// Host test for CaptiveRedirect (and HttpsRedirect behind it): the
// probes phones and laptops make for a captive portal, the device's own
// names and addresses, any port and case, active and not, through the
// real lexer and connection state machine.
//
//   g++ -std=c++14 -Wall -Wextra -Iinc -I../inc test/CaptiveRedirect_test.cpp src/*.cpp -o CaptiveRedirect_test
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include "HttpConnection.h"
#include "HttpLexer.h"
#include "HttpRedirect.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

struct Out : HttpOutput {
    std::string data;
    bool write(const void* d, size_t n) override { data.append(static_cast<const char*>(d), n); return true; }
};
struct Sink : HttpTokenSink {
    std::deque<HttpToken> q;
    bool put(const HttpToken& t) override { q.push_back(t); return true; }
};
struct Web {
    HttpRoutes& routes;
    uint8_t arena[2048];
    Out out;
    HttpConnection conn{routes, arena, sizeof arena, out};
    HttpLexer lx;
    Sink sink;
    explicit Web(HttpRoutes& r) : routes(r) {}
    std::string get(const std::string& host, const std::string& target, const std::string& method = "GET") {
        out.data.clear();
        conn.reset();
        lx.reset();
        std::string req = method + " " + target + " HTTP/1.1\r\n";
        if (!host.empty()) req += "Host: " + host + "\r\n";
        if (method == "POST") req += "Content-Length: 0\r\n";
        req += "\r\n";
        lx.feed(reinterpret_cast<const uint8_t*>(req.data()), req.size(), sink);
        while (!sink.q.empty()) { conn.onToken(sink.q.front()); sink.q.pop_front(); }
        return out.data;
    }
    static std::string header(const std::string& r, const std::string& name) {
        const size_t at = r.find("\r\n" + name + ": ");
        if (at == std::string::npos) return "";
        const size_t v = at + name.size() + 4;
        return r.substr(v, r.find("\r\n", v) - v);
    }
};

int main() {
    const char* names[] = {"bucket-1a2b", "Bucket.lan"};
    CaptiveRedirect portal("https://192.168.4.1/setup", names, 2);
    HttpRoutes routes;
    routes.on(HttpMethod::Get, "/*", CaptiveRedirect::handler, &portal);
    routes.on(HttpMethod::Post, "/*", CaptiveRedirect::handler, &portal);
    Web w(routes);

    std::printf("own hosts\n");
    check(portal.isOwnHost("192.168.4.1") && portal.isOwnHost("10.0.0.23"), "IPv4 addresses");
    check(portal.isOwnHost("bucket-1a2b.local") && portal.isOwnHost("BUCKET-1A2B.LOCAL"), ".local names, any case");
    check(portal.isOwnHost("bucket.lan") && portal.isOwnHost("bucket-1a2b"), "the names given, any case");
    check(!portal.isOwnHost("captive.apple.com") && !portal.isOwnHost("connectivitycheck.gstatic.com"),
          "a probe's host isn't");
    check(!portal.isOwnHost("1.2.3") && !portal.isOwnHost("1.2.3.4.5") && !portal.isOwnHost("256.1.1.1") &&
              !portal.isOwnHost("1.2.3.a") && !portal.isOwnHost("1..2.3") && !portal.isOwnHost(".local") &&
              !portal.isOwnHost("") && !portal.isOwnHost(nullptr),
          "not addresses: 3 or 5 parts, 256, letters, an empty part; a bare .local; nothing");

    std::printf("not active: everything to HTTPS\n");
    std::string r = w.get("connectivitycheck.gstatic.com", "/generate_204");
    check(has(r, "HTTP/1.1 301") && Web::header(r, "Location") == "https://connectivitycheck.gstatic.com/generate_204",
          "a probe goes to HTTPS at its own host (as HttpsRedirect does)");

    portal.setActive(true);
    std::printf("active: probes to the portal\n");
    struct Probe { const char* host; const char* target; const char* who; };
    const Probe probes[] = {
        {"connectivitycheck.gstatic.com", "/generate_204", "Android"},
        {"clients3.google.com", "/generate_204", "Android, older"},
        {"captive.apple.com", "/hotspot-detect.html", "Apple"},
        {"www.apple.com", "/library/test/success.html", "Apple, older"},
        {"www.msftconnecttest.com", "/connecttest.txt", "Windows"},
        {"www.msftncsi.com", "/ncsi.txt", "Windows, older"},
        {"detectportal.firefox.com", "/canonical.html", "Firefox"},
        {"nmcheck.gnome.org", "/check_network_status.txt", "GNOME"},
        {"example.com:8080", "/anything?x=1", "a page, another port"},
    };
    bool all = true, uncached = true, linked = true;
    for (const Probe& p : probes) {
        r = w.get(p.host, p.target);
        const bool ok = has(r, "HTTP/1.1 302") && Web::header(r, "Location") == "https://192.168.4.1/setup";
        if (!ok) std::printf("    (%s: %s)\n", p.who, r.substr(0, r.find("\r\n")).c_str());
        all &= ok;
        uncached &= Web::header(r, "Cache-Control") == "no-store";
        linked &= has(r, "<a href=\"https://192.168.4.1/setup\">");
    }
    check(all, "302 to the portal: Android, Apple, Windows, Firefox, GNOME, any page");
    check(uncached, "never cached (a cached redirect would outlive the AP)");
    check(linked, "with a link in the body");
    r = w.get("captive.apple.com", "/hotspot-detect.html", "POST");
    check(has(r, "302"), "POST too");
    r = w.get("", "/");
    check(has(r, "HTTP/1.1 400"), "no Host: 400 from the connection (HTTP/1.1 requires one)");

    std::printf("active: the device itself to HTTPS\n");
    r = w.get("192.168.4.1", "/hmi");
    check(has(r, "301") && Web::header(r, "Location") == "https://192.168.4.1/hmi", "the AP address");
    r = w.get("10.0.0.23:80", "/api/tags?names=a,b");
    check(Web::header(r, "Location") == "https://10.0.0.23/api/tags?names=a,b", "the station address, port dropped, query kept");
    r = w.get("Bucket-1a2b.Local", "/");
    check(Web::header(r, "Location") == "https://Bucket-1a2b.Local/", ".local, its case kept");
    r = w.get("bucket.lan", "/x");
    check(Web::header(r, "Location") == "https://bucket.lan/x", "a name given");

    CaptiveRedirect other("https://192.168.4.1/", nullptr, 0, 8443);
    HttpRoutes r2;
    r2.on(HttpMethod::Get, "/*", CaptiveRedirect::handler, &other);
    Web w2(r2);
    other.setActive(true);
    r = w2.get("192.168.4.1", "/a");
    check(Web::header(r, "Location") == "https://192.168.4.1:8443/a", "another HTTPS port");
    r = w2.get("probe.example", "/a");
    check(Web::header(r, "Location") == "https://192.168.4.1/", "no names given: probes still to the portal");
    other.setActive(false);
    check(!other.active() && has(w2.get("probe.example", "/a"), "301"), "setActive(false)");

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
