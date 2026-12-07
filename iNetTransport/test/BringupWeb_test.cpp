// Host test for the B-L475E-IOT01A bring-up's web HMI
// (examples/b_l475e_iot01a_bringup/Core/Src/web.cpp), compiled as the
// firmware compiles it (BRINGUP_LITTLEFS) against test/stub's FreeRTOS and
// test/stub_cmsis's CMSIS-RTOS2:
//  - the pages are the real ones: iDisplay's hmi_gen.py makes the preview
//    of hmi/bringup.json and tools/embed_pages.py turns it (and a gzipped
//    copy) into web_pages.cpp, as the firmware's build does;
//  - web_install_pages() on LittleFS on a simulated MX25R6435F
//    (QspiNorFlash over SimQspiBus): written on a blank chip, left alone
//    when the same (nothing programmed), rewritten when the firmware's page
//    changes, removed when it can't be written;
//  - WebHmi on xEthernet over SocketNetDevice (127.0.0.1), asked by curl:
//    / redirects to the page in Live mode, the page from the flash first
//    (plain and gzipped), the firmware's copy without a flash, /api/tags
//    as the page's Live mode asks it;
//  - every tag the HMI JSON names is in bringup.cpp's tag table.
//
// Needs curl, Python 3 (at build time) and LITTLEFS_DIR.
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include "cmsis_os2.h"
#include "NetSockets.h"
#include "SocketNetDevice.h"
#include "xEthernet.h"
#include "QspiNorFlash.h"
#include "LittleFsNor.h"
#include "HttpLittleFsFiles.h"
#include "SimQspiNor.h"
#include "xTagTable.h"
#include "web.h"

using namespace std::chrono;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

// The firmware's log.h, here to stdout.
extern "C" void log_printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::printf("    log: ");
    std::vprintf(fmt, ap);
    std::printf("\n");
    va_end(ap);
}

static std::string run(const std::string& cmd) {
    std::string out;
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    pclose(p);
    return out;
}
static uint16_t freePort() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t len = sizeof a;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
    ::close(fd);
    return ntohs(a.sin_port);
}
static std::string readFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

// The simulated chip's clock: moved on by the flash's yields, which all run
// under the file system's lock.
static uint64_t g_us = 0;
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
static void yieldFn(void*) { g_us += 100; }

class StdLock : public iLock {
public:
    void lock() override { m_.lock(); }
    void unlock() override { m_.unlock(); }

private:
    std::mutex m_;
};

static std::string page(size_t i) {
    return std::string(reinterpret_cast<const char*>(kWebPages[i].data), kWebPages[i].size);
}

// The names the HMI JSON reads ("value", "state", "time", "choice" items).
static std::set<std::string> jsonTags(const std::string& json) {
    std::set<std::string> out;
    for (const char* key : {"\"value\": \"", "\"state\": \"", "\"time\": \"", "\"choice\": \""}) {
        for (size_t p = json.find(key); p != std::string::npos; p = json.find(key, p + 1)) {
            const size_t b = p + std::strlen(key);
            out.insert(json.substr(b, json.find('"', b) - b));
        }
    }
    return out;
}

static void pages() {
    std::printf("the pages the firmware carries\n");
    check(kWebPageCount == 2 && std::strcmp(kWebPages[0].path, "/hmi.html") == 0 &&
              std::strcmp(kWebPages[1].path, "/hmi.html.gz") == 0,
          "/hmi.html and /hmi.html.gz");
    check(has(page(0), "<!doctype html>") && has(page(0), "/api/tags?names=") && has(page(0), "#live"),
          "hmi_gen.py's preview page, with its Live mode");
    check(kWebPages[1].size > 18 && kWebPages[1].data[0] == 0x1F && kWebPages[1].data[1] == 0x8B &&
              kWebPages[1].size < kWebPages[0].size / 2,
          "the gzipped copy: a gzip stream, under half the size");

    const std::set<std::string> want = jsonTags(readFile(BRINGUP_DIR "/hmi/bringup.json"));
    const std::string src = readFile(BRINGUP_DIR "/Core/Src/bringup.cpp");
    std::string missing;
    for (const std::string& t : want) {
        if (!has(src, "xTagTable::var(\"" + t + "\"") && !has(src, "xTagTable::get(\"" + t + "\"")) missing += " " + t;
    }
    check(want.size() >= 15 && missing.empty(), ("every tag hmi/bringup.json reads is in bringup.cpp's table" +
                                                 (missing.empty() ? std::string() : ": missing" + missing)).c_str());
    for (const std::string& t : want) {
        if (!has(page(0), "\"" + t + "\"")) {
            check(false, ("the page knows " + t).c_str());
            return;
        }
    }
    check(true, "and the page knows each of them");
}

struct FlashRig {
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash;
    StdLock lock;
    LittleFsNor fs;
    HttpLittleFsFiles files;
    static QspiNorFlash::Config qc() {
        QspiNorFlash::Config c;
        c.yield = yieldFn;
        c.now = clockFn;
        return c;
    }
    static LittleFsNor::Config lc(iLock* l) {
        LittleFsNor::Config c;
        c.lock = l;
        return c;
    }
    FlashRig() : flash(bus, qc()), fs(flash, lc(&lock)), files(fs, "/www") {}
    std::string onFlash(const char* path) {
        size_t n = 0;
        void* f = files.open(path, n);
        if (f == nullptr) return "(none)";
        std::string s(n, '\0');
        size_t got = 0;
        while (got < n) {
            const size_t r = files.read(f, got, reinterpret_cast<uint8_t*>(&s[got]), n - got);
            if (r == 0) break;
            got += r;
        }
        files.close(f);
        return got == n ? s : "(short)";
    }
};

static void install(FlashRig& r) {
    std::printf("installing the pages on the flash\n");
    check(r.flash.begin() && r.fs.mount(), "MX25R6435F found, LittleFS formatted and mounted");

    WebInstall in = web_install_pages(r.files, kWebPages, kWebPageCount, "/www");
    check(in.written == 2 && in.same == 0 && in.failed == 0, "a blank chip: both pages written");
    check(r.onFlash("/hmi.html") == page(0) && r.onFlash("/hmi.html.gz") == page(1), "both on the flash, whole");

    const uint32_t programs = r.fs.programs(), erases = r.fs.erases();
    in = web_install_pages(r.files, kWebPages, kWebPageCount, "/www");
    check(in.same == 2 && in.written == 0 && in.failed == 0, "the next start: both the same");
    check(r.fs.programs() == programs && r.fs.erases() == erases, "and nothing programmed or erased for it");

    static const uint8_t v2[] = "<!DOCTYPE html><p>a newer firmware's page";
    const HttpMemoryFiles::File changed[] = {{"/hmi.html", v2, sizeof v2 - 1}, kWebPages[1]};
    in = web_install_pages(r.files, changed, 2, "/www");
    check(in.written == 1 && in.same == 1 && r.onFlash("/hmi.html") == std::string(reinterpret_cast<const char*>(v2)),
          "a firmware with a changed page: that one rewritten, the other left");
    in = web_install_pages(r.files, kWebPages, kWebPageCount, "/www");
    check(in.written == 1 && in.same == 1 && r.onFlash("/hmi.html") == page(0), "and back again");

    // A chip that fails every program: the new page can't go on, and the old
    // one mustn't be served in its place.
    r.chip.failProgram = true;
    in = web_install_pages(r.files, changed, 2, "/www");
    const std::string left = r.onFlash("/hmi.html");
    check(in.failed == 1 && in.written == 0 && in.same == 1, "programs failing: the changed page counted as failed");
    check(left == page(0), "the older page is still there (removing it needs programs too): web_start() then "
                           "serves the firmware's pages only (checked below)");
    r.chip.failProgram = false;
    in = web_install_pages(r.files, kWebPages, kWebPageCount, "/www");
    check(in.failed == 0 && r.onFlash("/hmi.html") == page(0) && r.onFlash("/hmi.html.gz") == page(1),
          "programs working again: the pages back on the next start");
}

static void serve(FlashRig& r) {
    std::printf("serving them\n");
    SocketNetDevice dev;
    xNetInterface::Config ncfg;
    ncfg.maxSockets = 8;
    ncfg.ntpIntervalMs = 0;
    xEthernet eth(dev, ncfg);
    NetConfig net;
    net.ip = IpAddress(127, 0, 0, 1);
    net.subnet = IpAddress(255, 0, 0, 0);
    eth.begin(net);
    std::atomic<bool> quit{false};
    std::thread driver([&] { while (!quit) eth.service(20); });
    eth.waitAddress(2000);

    uint32_t heap = 9216, up = 4425;
    int32_t rssi = -58;
    bool link = true;
    using idisplay::xTagTable;
    const xTagTable::Entry entries[] = {
        xTagTable::var("sys.heap", heap), xTagTable::var("sys.time", up), xTagTable::var("wifi.rssi", rssi),
        xTagTable::var("wifi.link", link),
    };
    xTagTable tags(entries, 4);

    WebConfig wc;
    wc.port = freePort();
    WebHmi web(eth, tags, &r.files, wc);
    check(web.begin(), "WebHmi: routes and buffers");
    std::thread daemon([&] { web.run(); });
    const std::string base = "http://127.0.0.1:" + std::to_string(wc.port);
    const std::string curl = "curl -s --noproxy '*' --max-time 10 ";
    std::string out;
    for (int i = 0; i < 100 && (out = run(curl + "-D - -o /dev/null " + base + "/")).empty(); ++i) {
        std::this_thread::sleep_for(milliseconds(20));
    }
    check(has(out, "HTTP/1.1 302") && has(out, "Location: /hmi.html#live"), "/: 302 to /hmi.html#live");
    check(run(curl + base + "/hmi.html") == page(0), "/hmi.html: the page, from the flash");
    out = run(curl + "--compressed -D - " + base + "/hmi.html");
    check(has(out, "Content-Encoding: gzip") && out.size() > page(0).size() &&
              out.compare(out.size() - page(0).size(), std::string::npos, page(0)) == 0,
          "/hmi.html to a client taking gzip: the gzipped copy, the same page unpacked");
    check(run(curl + "-o /dev/null -w '%{http_code}' " + base + "/nope.html") == "404", "/nope.html: 404");

    const char* names = "sys.heap,wifi.rssi,wifi.link,sys.time,no.such";
    check(run(curl + "'" + base + "/api/tags?names=" + names + "'") ==
              "{\"tags\":[{\"name\":\"sys.heap\",\"value\":9216},{\"name\":\"wifi.rssi\",\"value\":-58},"
              "{\"name\":\"wifi.link\",\"value\":true},{\"name\":\"sys.time\",\"value\":4425},"
              "{\"name\":\"no.such\",\"error\":\"not found\"}]}",
          "/api/tags?names=...: values, a bool, an unknown tag");
    heap = 8000;
    rssi = -71;
    link = false;
    check(run(curl + "'" + base + "/api/tags?names=sys.heap,wifi.rssi,wifi.link'") ==
              "{\"tags\":[{\"name\":\"sys.heap\",\"value\":8000},{\"name\":\"wifi.rssi\",\"value\":-71},"
              "{\"name\":\"wifi.link\",\"value\":false}]}",
          "the values as they are now");
    check(run(curl + "'" + base + "/api/tags?x=1&names=sys%2Eheap,wifi.rssi&y=2'") ==
              "{\"tags\":[{\"name\":\"sys.heap\",\"value\":8000},{\"name\":\"wifi.rssi\",\"value\":-71}]}",
          "names= between other parameters, percent-encoded");
    check(run(curl + "'" + base + "/api/tags?namesake=wifi.rssi&names=sys.heap'") ==
              "{\"tags\":[{\"name\":\"sys.heap\",\"value\":8000}]}",
          "a parameter whose name only starts with \"names\" isn't it");
    out = run(curl + "-D - " + base + "/api/tags?names=sys.heap");
    check(has(out, "Content-Type: application/json") && has(out, "Cache-Control: no-store"), "JSON, never cached");
    check(run(curl + "-o /dev/null -w '%{http_code}' " + base + "/api/tags") == "400", "/api/tags without names: 400");
    std::string many = "names=";
    for (int i = 0; i < 60; ++i) many += "abcdefgh" + std::to_string(i) + ",";
    check(run(curl + "-o /dev/null -w '%{http_code}' '" + base + "/api/tags?" + many + "&x=1'") == "414",
          "a names= too long to copy out: 414");
    check(run(curl + "-o /dev/null -w '%{http_code}' -X POST -d x " + base + "/api/tags?names=sys.heap") == "405",
          "POST /api/tags: 405 (read only)");

    // The flash first: a page changed on it is what's served.
    check(r.files.writeFile("/hmi.html", reinterpret_cast<const uint8_t*>("flash copy"), 10) &&
              run(curl + base + "/hmi.html") == "flash copy",
          "a page on the flash is served before the firmware's");
    check(r.files.remove("/hmi.html") && run(curl + base + "/hmi.html") == page(0),
          "without it there: the firmware's copy");

    // No file system at all: the firmware's pages.
    WebConfig wc2;
    wc2.port = freePort();
    WebHmi bare(eth, tags, nullptr, wc2);
    check(bare.begin(), "a second WebHmi without a flash");
    std::thread daemon2([&] { bare.run(); });
    const std::string base2 = "http://127.0.0.1:" + std::to_string(wc2.port);
    for (int i = 0; i < 100 && (out = run(curl + base2 + "/hmi.html")).empty(); ++i) {
        std::this_thread::sleep_for(milliseconds(20));
    }
    check(out == page(0), "without a flash: /hmi.html from the firmware");
    out = run(curl + "--compressed -D - " + base2 + "/hmi.html");
    check(has(out, "Content-Encoding: gzip"), "and its gzipped copy");

    // web_start(), the bring-up's: a flash holding another page that can't
    // be replaced is left out, so the firmware's page is served.
    check(r.files.writeFile("/hmi.html", reinterpret_cast<const uint8_t*>("an older page"), 13), "an older page on the flash");
    r.chip.failProgram = true;
    WebConfig wc3;
    wc3.port = freePort();
    check(web_start(eth, tags, &r.fs, wc3), "web_start() with the flash refusing programs");
    const WebInstall in = web_install_result();
    check(in.failed == 1 && in.same == 1 && r.onFlash("/hmi.html") == "an older page",
          "hmi.html counted as failed, the older page still on the flash");
    const std::string base3 = "http://127.0.0.1:" + std::to_string(wc3.port);
    for (int i = 0; i < 100 && (out = run(curl + base3 + "/hmi.html")).empty(); ++i) {
        std::this_thread::sleep_for(milliseconds(20));
    }
    check(out == page(0), "web_start(): the firmware's page served, not the flash's older one");
    check(web_stats().requests >= 1, "web_stats()");
    web_stop();
    for (int i = 0; i < 500 && simrtos::cmsisThreads() > 0; ++i) std::this_thread::sleep_for(milliseconds(10));
    check(simrtos::cmsisThreads() == 0, "web_stop(): its daemon thread has returned");
    r.chip.failProgram = false;

    const xHttpServer::Stats st = web.stats();
    check(st.requests >= 12 && st.spawnFailures == 0, "the server's counters");

    web.stop();
    bare.stop();
    daemon.join();
    daemon2.join();
    quit = true;
    driver.join();
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    pages();
    FlashRig r;
    install(r);
    serve(r);
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
