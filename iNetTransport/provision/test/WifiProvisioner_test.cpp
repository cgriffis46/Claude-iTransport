// Host test for WifiProvisioner: first start with no credentials, the
// setup gesture (window, hold, release, late presses), the factory reset
// hold, credentials saved on the AP and the window that follows, clients
// keeping the AP open up to the cap, nextWakeMs(), and the tick wrap.
//
//   g++ -std=c++14 -Wall -Wextra -I../inc WifiProvisioner_test.cpp ../src/WifiProvisioner.cpp -o WifiProvisioner_test
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "WifiProvisioner.h"

typedef WifiProvisioner::Mode Mode;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Polls every 10 ms after t up to and including t + ms, as an owner woken
// by nextWakeMs() would at the latest; t ends at t + ms.
static void run(WifiProvisioner& p, uint32_t& t, uint32_t ms) {
    for (uint32_t end = t + ms; t != end;) {
        t += 10;
        p.poll(t);
    }
}

static void testFirstStart() {
    std::printf("first start, no credentials\n");
    WifiProvisioner p;
    uint32_t t = 1000;
    p.begin(t, false, false);
    check(p.mode() == Mode::AccessPoint && p.changed(), "the AP, at once");
    check(!p.setupOpen() && p.nextWakeMs(t) == 0xFFFFFFFFu, "untimed: nothing to wake for");
    run(p, t, 3600000);
    check(p.mode() == Mode::AccessPoint && !p.changed(), "still the AP an hour later");

    // Credentials saved on the setup page: the station joins too, and the
    // AP stays until 10 min after the station has its address.
    p.credentials(true, t);
    check(p.mode() == Mode::Both && p.changed(), "credentials: AP and station");
    run(p, t, 20000);
    check(p.mode() == Mode::Both, "waiting for the address");
    p.stationUp(true, t);
    check(p.setupLeftMs(t) == 600000, "the address: 10 min left");
    run(p, t, 599990);
    check(p.mode() == Mode::Both, "just under 10 min: still both");
    run(p, t, 20);
    check(p.mode() == Mode::Station && p.changed(), "then the station only");
}

static void testBadCredentials() {
    std::printf("credentials that never connect\n");
    WifiProvisioner p;
    uint32_t t = 0;
    p.begin(t, false, false);
    p.credentials(true, t);
    run(p, t, 30 * 60000 - 10);
    check(p.mode() == Mode::Both, "29:59 without an address: still both");
    run(p, t, 20);
    check(p.mode() == Mode::Station, "30 min: the AP closes regardless (the gesture opens it again)");
    p.credentials(false, t);
    check(p.mode() == Mode::AccessPoint && !p.setupOpen(), "credentials erased: the untimed AP");
}

static void testGesture() {
    std::printf("the setup gesture\n");
    WifiProvisioner p;
    uint32_t t = 5000;
    p.begin(t, true, false);
    check(p.mode() == Mode::Station && p.changed(), "credentials: the station only");
    run(p, t, 2000);
    p.button(true, t);
    check(p.gestureInProgress(), "pressed 2 s after power-up: a gesture");
    check(p.nextWakeMs(t) == 5000, "wake when the hold is long enough");
    run(p, t, 4990);
    check(p.mode() == Mode::Station, "4.99 s: not yet");
    run(p, t, 20);
    check(p.mode() == Mode::Both && p.changed() && p.setupOpen(), "5 s: AP and station");
    check(p.nextWakeMs(t) == 10000 - 10, "next wake: the reset threshold");
    p.button(false, t);
    check(!p.gestureInProgress() && !p.takeFactoryReset(), "let go: no reset");
    check(p.setupLeftMs(t) == 600000 - 10, "10 min from the hold");
    run(p, t, 300000);
    p.stationUp(false, t);
    p.stationUp(true, t);            // the station reconnects mid-window
    check(p.setupLeftMs(t) == 300000 - 10, "a reconnect doesn't restart the window");
    run(p, t, 300000);
    check(p.mode() == Mode::Station, "after 10 min: off again");
    check(p.stats().setups == 1, "counted");

    // A press after the window, or let go too soon, opens nothing.
    WifiProvisioner q;
    t = 0;
    q.begin(t, true, false);
    run(q, t, 10010);
    q.button(true, t);
    check(!q.gestureInProgress(), "pressed 10.01 s after power-up: not a gesture");
    run(q, t, 6000);
    check(q.mode() == Mode::Station, "and nothing opens");
    q.button(false, t);
    WifiProvisioner r;
    t = 0;
    r.begin(t, true, false);
    r.button(true, t);
    run(r, t, 4000);
    r.button(false, t);
    run(r, t, 5000);
    check(r.mode() == Mode::Station, "held 4 s: nothing");
    r.button(true, t);           // 9 s in: still inside the window
    run(r, t, 5000);
    check(r.mode() == Mode::Both, "a second press inside the window, held 5 s: opens");
    r.button(false, t);
    r.button(true, t);           // pressed again after the window: ignored, no reset
    run(r, t, 20000);
    check(!r.takeFactoryReset(), "a later press can't reset");

    // A press read at begin() (a board without a strapping pin).
    WifiProvisioner s;
    t = 0;
    s.begin(t, true, true);
    run(s, t, 5000);
    check(s.mode() == Mode::Both, "pressed at begin(): counts from then");
}

static void testFactoryReset() {
    std::printf("factory reset\n");
    WifiProvisioner p;
    uint32_t t = 0;
    p.begin(t, true, false);
    p.button(true, t);
    run(p, t, 14990);
    check(p.mode() == Mode::Both && !p.takeFactoryReset(), "14.99 s: setup open, no reset");
    run(p, t, 20);
    check(p.takeFactoryReset() && !p.takeFactoryReset(), "15 s: reset, once");
    // Still held: it doesn't repeat.
    run(p, t, 20000);
    check(!p.takeFactoryReset(), "held on: no second reset");
    p.button(false, t);
    p.credentials(false, t);     // the owner erased everything
    check(p.mode() == Mode::AccessPoint && !p.setupOpen(), "the untimed AP, as a new device");
    check(p.stats().resets == 1, "counted");

    // Released at exactly 15 s: the release's poll still counts it.
    WifiProvisioner q;
    t = 0;
    q.begin(t, true, false);
    q.button(true, t);
    for (uint32_t end = t + 15000; t != end; t += 1000) q.poll(t);   // polled only every second
    q.button(false, t);
    check(q.takeFactoryReset(), "let go at 15.000 s, between polls: the reset counts");
}

static void testClients() {
    std::printf("clients on the AP\n");
    WifiProvisioner p;
    uint32_t t = 0;
    p.begin(t, true, false);
    p.button(true, t);
    run(p, t, 5000);
    p.button(false, t);
    p.apClients(1, t);
    run(p, t, 600000);
    check(p.mode() == Mode::Both && p.stats().extended == 1, "a client on at 10 min: extended");
    run(p, t, 600000);
    check(p.mode() == Mode::Both, "still on at 20 min: extended again");
    run(p, t, 600000);
    check(p.mode() == Mode::Station, "30 min: closed regardless");
    check(p.stats().extended == 2, "two extensions");

    WifiProvisioner q;
    t = 0;
    q.begin(t, true, false);
    q.button(true, t);
    run(q, t, 5000);
    q.button(false, t);
    q.apClients(1, t);
    run(q, t, 300000);
    q.apClients(0, t);
    run(q, t, 300000);
    check(q.mode() == Mode::Station, "the client left before 10 min: closes on time");
}

static void testCredentialsInSetup() {
    std::printf("new credentials during a setup window\n");
    WifiProvisioner p;
    uint32_t t = 0;
    p.begin(t, true, false);
    p.stationUp(true, t);
    p.button(true, t);
    run(p, t, 5000);
    p.button(false, t);
    run(p, t, 120000);
    p.stationUp(false, t);
    p.credentials(true, t);          // a new network
    run(p, t, 600000);
    check(p.mode() == Mode::Both, "the window waits for the new address");
    p.stationUp(true, t);
    check(p.setupLeftMs(t) <= 600000 && p.setupLeftMs(t) > 0, "then 10 min more (within the cap)");
    run(p, t, 600000);
    check(p.mode() == Mode::Station, "and closes");
}

static void testWrap() {
    std::printf("tick wrap\n");
    WifiProvisioner p;
    uint32_t t = 0xFFFFF000u;
    p.begin(t, true, false);
    p.button(true, t);
    run(p, t, 5000);
    p.button(false, t);
    check(p.mode() == Mode::Both && t < 0x1000u, "the hold across the wrap");
    run(p, t, 599990);
    check(p.mode() == Mode::Both, "the window across the wrap");
    run(p, t, 20);
    check(p.mode() == Mode::Station, "closes on time");
    check(p.nextWakeMs(t) == 0xFFFFFFFFu, "nothing pending");

    // The window's end past the wrap, its start before it.
    WifiProvisioner q;
    t = 0xFFFFFFFFu - 400000u;
    q.begin(t, true, false);
    q.button(true, t);
    run(q, t, 5000);
    q.button(false, t);
    run(q, t, 300000);
    check(q.mode() == Mode::Both && q.setupLeftMs(t) == 300000, "5 min in, still open, before the wrap");
    run(q, t, 299990);
    check(q.mode() == Mode::Both && t < 0x80000000u, "past the wrap, 10 ms left: open");
    run(q, t, 10);
    check(q.mode() == Mode::Station, "and closes on time");
}

static bool counterRandom(uint8_t* b, size_t n, void* ctx) {
    unsigned& c = *static_cast<unsigned*>(ctx);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(c++);
    return true;
}
static bool highRandom(uint8_t* b, size_t n, void*) {
    std::memset(b, 0xF0, n);
    return true;
}
static bool failRandom(uint8_t*, size_t, void*) { return false; }
static bool libcRandom(uint8_t* b, size_t n, void*) {
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(std::rand() >> 7);
    return true;
}

static void testPassword() {
    std::printf("AP password\n");
    char pw[64];
    unsigned c = 0;
    check(provision::makePassword(pw, sizeof pw, 12, counterRandom, &c) && std::strlen(pw) == 12, "12 characters");
    check(std::strncmp(pw, provision::kPasswordAlphabet, 12) == 0, "bytes 0..11 map to the alphabet's first 12");
    check(std::strlen(provision::kPasswordAlphabet) == 56, "56 letters");
    bool clear = true;
    for (const char* p = provision::kPasswordAlphabet; *p; ++p) clear &= std::strchr("0O1lI", *p) == nullptr;
    check(clear, "no 0, O, 1, l or I");
    c = 220;                     // 220..223 used, 224..255 thrown away, then 0..
    provision::makePassword(pw, sizeof pw, 8, counterRandom, &c);
    check(pw[0] == provision::kPasswordAlphabet[220 % 56] && pw[3] == provision::kPasswordAlphabet[223 % 56] &&
              pw[4] == provision::kPasswordAlphabet[0],
          "224..255 rejected (uniform)");
    // Uniformity over many draws: each letter within 10 % of the mean.
    std::srand(7);
    unsigned counts[256] = {0};
    for (int i = 0; i < 20000; ++i) {
        provision::makePassword(pw, sizeof pw, 63, libcRandom, nullptr);
        for (const char* p = pw; *p; ++p) ++counts[static_cast<uint8_t>(*p)];
    }
    const double mean = 20000.0 * 63 / 56;
    bool even = true;
    for (const char* p = provision::kPasswordAlphabet; *p; ++p) {
        const double d = counts[static_cast<uint8_t>(*p)] / mean;
        even &= d > 0.9 && d < 1.1;
    }
    check(even, "each letter about as often (20000 x 63 draws)");
    check(!provision::makePassword(pw, sizeof pw, 7, counterRandom, &c) && pw[0] == 0, "7: too short for WPA2");
    check(!provision::makePassword(pw, sizeof pw, 64, counterRandom, &c), "64: too long");
    check(!provision::makePassword(pw, 12, 12, counterRandom, &c), "no room for the 0");
    check(!provision::makePassword(pw, sizeof pw, 12, failRandom, nullptr) && pw[0] == 0, "random failed: nothing");
    check(!provision::makePassword(pw, sizeof pw, 12, highRandom, nullptr) && pw[0] == 0,
          "a generator stuck above 223: refused, not looped on");
}

int main() {
    testPassword();
    testFirstStart();
    testBadCredentials();
    testGesture();
    testFactoryReset();
    testClients();
    testCredentialsInSetup();
    testWrap();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
