// The bring-up firmware's test services (examples/stm32l432kc_atwin1500c_bringup/
// Core/Src/services.cpp) on the PC, as the ATWINC1500 build runs them: an
// echo service with three clients at once, each connection on a thread
// created for it, over xWifi and winc1500<FakeWincSpi, 3> on the simulated
// module (test/sim/SimWinc1500.h). CMSIS-RTOS2 is test/stub_cmsis over the
// simulated FreeRTOS in test/stub.
//
// Several clients streaming at once, a fourth while all three are busy,
// threads ending with their connections, and churn.
//
//   g++ -std=c++17 -pthread -Istub_cmsis -Istub -Isim -I../inc -I../hw/freertos/inc
//       -I../winc1500/inc -I../examples/stm32l432kc_atwin1500c_bringup/Core/Inc
//       -I<iTransport>/itransport/inc BringupServices_test.cpp
//       ../examples/stm32l432kc_atwin1500c_bringup/Core/Src/services.cpp
//       ../hw/freertos/src/xNetInterface.cpp ../hw/freertos/src/xClient.cpp
//       ../hw/freertos/src/xWifi.cpp -o BringupServices_test
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "cmsis_os2.h"
#include "SimWinc1500.h"
#include "Winc1500.h"
#include "services.h"
#include "xWifi.h"

using namespace std::chrono;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static long msSince(steady_clock::time_point t0) {
    return static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
}
static void sleepMs(int ms) { std::this_thread::sleep_for(milliseconds(ms)); }
template <typename F>
static bool eventually(F f, int ms) {
    const auto t0 = steady_clock::now();
    while (!f()) {
        if (msSince(t0) > ms) return false;
        sleepMs(1);
    }
    return true;
}
static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 13 + (i >> 9));
    return v;
}

// The firmware's log, kept for the checks.
static std::mutex g_logMu;
static std::vector<std::string> g_log;
extern "C" void log_printf(const char* fmt, ...) {
    char b[160];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    std::lock_guard<std::mutex> l(g_logMu);
    g_log.push_back(b);
}
static int logged(const char* what) {
    std::lock_guard<std::mutex> l(g_logMu);
    int n = 0;
    for (auto& s : g_log) if (s.find(what) != std::string::npos) ++n;
    return n;
}

// A peer: connects to port 7 once something listens there.
static int peerConnect(SimWinc1500& sim) {
    int c = -1;
    eventually([&] { return (c = sim.peerConnect(7)) >= 0; }, 2000);
    return c;
}

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("the bring-up's echo service, three clients at once, on the simulated ATWINC1500\n");

    SimWinc1500 sim;
    sim.aps.push_back({"home", "secret123"});
    sim.recvMax = 1460;   // TCP segments as the module passes them on
    WINC1500::winc_param_t p;
    p.pollMs = 100;
    static WINC1500::winc1500<FakeWincSpi, 3> winc(p, sim);
    xNetInterface::Config cfg;
    cfg.maxSockets = 3;
    cfg.rxBufBytes = 1400;   // as the firmware
    static xWifi wifi(winc, cfg);
    sim.onIrq = [&] { wifi.interruptFromIsr(); };
    NetConfig net;
    net.dhcp = true;
    wifi.begin(net);
    std::atomic<bool> quit{false};
    std::thread clock([&] {
        const auto t0 = steady_clock::now();
        while (!quit) { sim.tick(static_cast<uint32_t>(msSince(t0))); sleepMs(1); }
    });
    std::thread driver([&] { while (!quit) wifi.service(50); });

    check(wifi.waitReady(3000) && wifi.join("home", "secret123", 3000) && wifi.waitAddress(2000), "module up, joined, address");
    static ServiceStats stats = {};
    services_start(wifi, "winc", stats, SERVICE_ECHO, 3);
    const int baseThreads = simrtos::cmsisThreads();
    check(baseThreads == 1, "one thread for the service: it listens");

    {
        const size_t total = 32768;
        int c[3];
        std::vector<uint8_t> in[3];
        for (int i = 0; i < 3; ++i) {
            c[i] = peerConnect(sim);
            in[i] = pattern(total, static_cast<uint8_t>(i * 50 + 3));
        }
        check(c[0] >= 0 && c[1] >= 0 && c[2] >= 0 &&
                  eventually([&] { return stats.connections == 3 && simrtos::cmsisThreads() == baseThreads + 3; }, 2000),
              "three peers: three connections, a thread each");
        const auto t0 = steady_clock::now();
        for (int i = 0; i < 3; ++i) sim.peerSend(c[i], in[i].data(), in[i].size());
        const bool done = eventually([&] {
            for (int i = 0; i < 3; ++i) if (sim.fromDevice(c[i]).size() < total) return false;
            return true;
        }, 20000);
        const long took = msSince(t0);
        bool whole = done;
        for (int i = 0; i < 3; ++i) whole = whole && sim.fromDevice(c[i]) == in[i];
        char what[120];
        std::snprintf(what, sizeof what, "32 KB sent on each at once comes back whole on each (%ld ms)", took);
        check(whole, what);

        // A fourth while all three are busy: nobody listens on port 7, the
        // module keeps it (a backlog of one), served when a slot frees.
        const int d = sim.peerConnect(7);
        sleepMs(300);
        check(d >= 0 && stats.connections == 3, "a fourth peer while three are served: waits");
        sim.peerClose(c[1]);
        check(eventually([&] { return logged("echo: closed, 32768 bytes") == 1; }, 2000), "a peer closes: its thread says so");
        sim.peerSend(d, std::string("fourth"));
        check(eventually([&] { return sim.fromDevice(d).size() == 6; }, 3000) && stats.connections == 4,
              "and the fourth is served in its slot");
        sim.peerClose(c[0]);
        sim.peerClose(c[2]);
        sim.peerClose(d);
        check(eventually([&] { return simrtos::cmsisThreads() == baseThreads; }, 3000),
              "every client thread ended with its connection");
        check(eventually([&] { return sim.openSockets() <= 1; }, 3000), "and gave its socket back (only the listener may be left)");
    }
    {
        int ok = 0;
        for (int i = 0; i < 20; ++i) {
            const int c = peerConnect(sim);
            if (c < 0) break;
            const std::string msg = "churn " + std::to_string(i);
            sim.peerSend(c, msg);
            if (eventually([&] { return sim.fromDevice(c).size() == msg.size(); }, 2000)) ++ok;
            sim.peerClose(c);
        }
        check(ok == 20, "20 connect / echo / close cycles");
        check(eventually([&] { return simrtos::cmsisThreads() == baseThreads; }, 3000), "no client thread left over");
    }
    check(logged("no thread") == 0, "every connection got its thread");
    check(services_idle_buffers_clear(), "every ended client's slot buffer wiped");
    // The stand-in reports 600 bytes never used: 424 of 1024 used.
    check(logged("echo: stack 424 of 1024 B used") == stats.connections && stats.clientStackPeak == 424,
          "each client thread logs its stack used as it ends; the peak kept");
    check(stats.listenerStackPeak == 424, "the listener's peak, measured at each connection");
    check(sim.misuse == 0, "the simulated module saw no misuse");
    for (auto& m : sim.misuseWhat) std::printf("    misuse: %s\n", m.c_str());
    check(winc.stats().heldReplies == 0, "no reply waited in the module for a buffer");

    quit = true;
    driver.join();
    clock.join();
    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    std::fflush(stdout);
    std::_Exit(g_failures ? 1 : 0);   // the service threads never end: don't wait for them
}
