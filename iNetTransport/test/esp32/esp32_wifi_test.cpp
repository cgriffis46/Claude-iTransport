// Host test for hw/esp32's EspIdfWifi and EspIdfSettings behind stand-in
// ESP-IDF headers (test/esp32/sim/, names and fields from ESP-IDF v5.3.2,
// the radio simulated in SimEsp32Wifi.h), driven by WifiProvisioner as the
// sensor box drives them: first start with the setup AP only, a client,
// credentials saved, the station joining while the AP stays, the AP
// closing, the network lost and found again, a wrong password retried,
// a new network while joined, off. Then the settings in NVS.
//
//   g++ -std=gnu++14 -Wall -Wextra -Isim -I../../inc -I../../provision/inc -I../../sockets/inc -I../../dns/inc
//       -I../../sntp/inc -I../../hw/esp32/inc esp32_wifi_test.cpp ../../hw/esp32/src/EspIdfWifi.cpp
//       ../../hw/esp32/src/EspIdfSettings.cpp ../../provision/src/WifiProvisioner.cpp -o esp32_wifi_test
#include <cstdio>
#include <cstring>
#include <vector>
#include "EspIdfSettings.h"
#include "EspIdfWifi.h"
#include "WifiProvisioner.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

typedef WifiProvisioner::Mode Mode;
typedef EspIdfWifi::Event Ev;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct Seen { Ev e; uint32_t v; };
static std::vector<Seen> g_seen;
static void onEvent(Ev e, uint32_t v, void*) { g_seen.push_back({e, v}); }
static bool saw(Ev e, uint32_t v = 0xFFFFFFFFu) {
    for (const Seen& s : g_seen) if (s.e == e && (v == 0xFFFFFFFFu || s.v == v)) return true;
    return false;
}
static uint32_t packed(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return (static_cast<uint32_t>(a) << 24) | (static_cast<uint32_t>(b) << 16) | (static_cast<uint32_t>(c) << 8) | d;
}

static void testWifi() {
    simEsp().reset();
    g_seen.clear();
    std::printf("begin\n");
    EspIdfWifi::Config bad;
    bad.apSsid = "DWC-bucket-1a2b";
    bad.apPassword = "short";
    EspIdfWifi refused(bad, onEvent, nullptr);
    check(refused.begin() == ESP_ERR_INVALID_ARG, "an AP password under 8 characters: refused");
    bad.apPassword = "12345678";
    bad.apSsid = "";
    EspIdfWifi refused2(bad, onEvent, nullptr);
    check(refused2.begin() == ESP_ERR_INVALID_ARG, "an empty SSID: refused");

    char apPass[] = "k7mQ3xT9pW2r";
    EspIdfWifi::Config wc;
    wc.apSsid = "DWC-bucket-1a2b";        // no password yet: the device makes one once the radio runs
    EspIdfWifi wifi(wc, onEvent, nullptr);
    simEsp().loopCreated = true;          // an application that made the default loop already
    check(wifi.begin() == ESP_OK, "begin() without an AP password; an existing default event loop is fine");
    check(simEsp().inited && simEsp().netifs == 2 && !simEsp().started, "both netifs, Wi-Fi initialised, the radio off");
    check(wifi.apply(Mode::AccessPoint) == ESP_ERR_INVALID_STATE && !simEsp().started, "an AP without a password: refused");
    check(wifi.apply(Mode::Station) == ESP_OK && simEsp().started && simEsp().connects == 0,
          "the station with no network: the radio runs, nothing joined");
    simEsp().deliver();
    check(wifi.setApPassword("short") == ESP_ERR_INVALID_ARG && wifi.setApPassword(apPass) == ESP_OK, "setApPassword()");
    std::memset(apPass, 'x', sizeof apPass - 1);   // copied

    std::printf("first start: the setup AP\n");
    WifiProvisioner prov;
    uint32_t now = 0;
    prov.begin(now, false, false);
    check(wifi.apply(prov.mode()) == ESP_OK, "apply(AccessPoint)");
    check(simEsp().mode == WIFI_MODE_AP && simEsp().started && simEsp().starts == 1, "mode AP, already started");
    check(simEsp().apSsid == "DWC-bucket-1a2b" && simEsp().apSsidLen == 15 && simEsp().apPass == "k7mQ3xT9pW2r",
          "the SSID with its length, the password as given at begin()");
    check(simEsp().apAuth == WIFI_AUTH_WPA2_PSK && simEsp().apMax == 2 && simEsp().apChannel == 1, "WPA2-PSK, 2 clients, channel 1");
    check(!wifi.apUp(), "not up until the event");
    simEsp().deliver();
    check(wifi.apUp() && saw(Ev::ApUp), "AP_START: up, and told");
    SocketNetDevice::Platform p = wifi.platform();
    NetConfig nc;
    check(p.linkUp(p.ctx) && p.address(nc, p.ctx) && nc.ip == IpAddress(192, 168, 4, 1) && nc.gateway == IpAddress(),
          "the platform: link up, 192.168.4.1, no gateway");
    check(simEsp().connects == 0, "no station: nothing joined");

    simApClient(true);
    simEsp().deliver();
    check(wifi.apClients() == 1 && saw(Ev::ApClients, 1), "a client: 1");
    simApClient(false);
    simApClient(false);              // a stray second leave
    simEsp().deliver();
    check(wifi.apClients() == 0, "two leaves for one client: 0, not 255");
    simApClient(true);
    simEsp().deliver();
    prov.apClients(wifi.apClients(), now);

    std::printf("credentials saved on the setup page\n");
    check(wifi.setStation("home", "home-pass") == ESP_OK && simEsp().connects == 0,
          "setStation() with the station off: kept, nothing joined");
    prov.credentials(true, now);
    check(prov.changed() && prov.mode() == Mode::Both, "the provisioner: both");
    g_seen.clear();
    check(wifi.apply(prov.mode()) == ESP_OK && simEsp().mode == WIFI_MODE_APSTA, "APSTA");
    check(simEsp().staSsid == "home" && simEsp().staPass == "home-pass" && simEsp().staAuth == WIFI_AUTH_WPA2_PSK,
          "the station's network, WPA2 or better");
    check(simEsp().connects == 1 && simEsp().starts == 1, "the station added to a running AP: joined at once, no restart");
    simEsp().deliver();
    check(wifi.stationUp() && saw(Ev::StationUp, packed(192, 168, 1, 57)), "GOT_IP: StationUp with 192.168.1.57");
    check(wifi.stationAddress() == IpAddress(192, 168, 1, 57), "stationAddress()");
    check(p.address(nc, p.ctx) && nc.ip == IpAddress(192, 168, 4, 1) && nc.dns == IpAddress(192, 168, 1, 1),
          "the platform keeps the AP's address while it's up (no sockets dropped), the station's DNS");
    check(!saw(Ev::ApDown) && wifi.apUp(), "the AP still up");
    prov.stationUp(true, now);

    std::printf("the setup window ends\n");
    prov.apClients(0, now);
    for (uint32_t end = now + 600000; now != end;) { now += 1000; prov.poll(now); }
    check(prov.changed() && prov.mode() == Mode::Station, "10 min after the address: the station only");
    g_seen.clear();
    wifi.apply(prov.mode());
    simEsp().deliver();
    check(simEsp().mode == WIFI_MODE_STA && saw(Ev::ApDown) && !wifi.apUp() && wifi.stationUp(), "AP_STOP: the AP down, the station still up");
    check(simEsp().connects == 1, "and not joined again");
    check(p.address(nc, p.ctx) && nc.ip == IpAddress(192, 168, 1, 57) && nc.gateway == IpAddress(192, 168, 1, 1),
          "the platform: the station's address and gateway now");

    std::printf("the network lost and found\n");
    g_seen.clear();
    simNetworkGone();
    simEsp().deliver();
    check(!wifi.stationUp() && saw(Ev::StationDown) && !p.linkUp(p.ctx), "lost: StationDown, no link");
    check(simEsp().timerArmed(), "a retry armed");
    simEsp().advanceUs(4999000);
    check(simEsp().connects == 1, "not before 5 s");
    simEsp().advanceUs(1000);
    check(simEsp().connects == 2 && simEsp().timerArmed(), "5 s: tried, out of range, armed again");
    simEsp().inRange = true;
    simEsp().advanceUs(5000000);
    check(simEsp().connects == 3 && wifi.stationUp() && !simEsp().timerArmed(), "back: joined, no retry pending");

    std::printf("a wrong password\n");
    wifi.setStation("home", "wrong");
    simEsp().deliver();
    check(simEsp().disconnects == 1 && simEsp().staPass == "wrong" && simEsp().staAuth == WIFI_AUTH_WPA2_PSK,
          "a new network while joined: left, the new one set (WPA2 or better)");
    check(!wifi.stationUp() && simEsp().connects == 4, "and tried at once");
    simEsp().advanceUs(20000000);
    check(simEsp().connects == 8 && !wifi.stationUp(), "then every 5 s: refused each time");
    wifi.setStation("home", "home-pass");
    simEsp().deliver();
    check(wifi.stationUp(), "the right one: joined");

    std::printf("open network, the gesture again, off\n");
    wifi.setStation("cafe", "");
    simEsp().netSsid = "cafe";
    simEsp().netPass = "";
    simEsp().deliver();
    simEsp().advanceUs(5000000);
    check(simEsp().staAuth == WIFI_AUTH_OPEN && wifi.stationUp(), "no password: an open network allowed");
    g_seen.clear();
    wifi.apply(Mode::Both);
    simEsp().deliver();
    check(simEsp().mode == WIFI_MODE_APSTA && wifi.apUp() && wifi.stationUp() && simEsp().starts == 1,
          "the AP added to a running station: up, the station kept");
    simNetworkGone();
    simEsp().deliver();
    check(simEsp().timerArmed(), "(a retry pending)");
    wifi.apply(Mode::Off);
    simEsp().deliver();
    check(!simEsp().timerArmed(), "Off: the retry disarmed");
    simEsp().inRange = true;
    check(!simEsp().started && !wifi.apUp() && !wifi.stationUp() && simEsp().stops == 1, "Off: stopped");
    const int c = simEsp().connects;
    simEsp().advanceUs(30000000);
    check(simEsp().connects == c, "and no retries after");
    wifi.apply(Mode::Station);
    simEsp().deliver();
    check(simEsp().started && simEsp().starts == 2 && wifi.stationUp(), "on again: started, STA_START joins");
}

static void testSettings() {
    std::printf("settings in NVS\n");
    simEsp().reset();
    simEsp().nvsInitResult = ESP_ERR_NVS_NEW_VERSION_FOUND;
    EspIdfSettings s("bucket");
    check(!s.get("x", nullptr, 0) && !s.ready(), "before begin(): nothing");
    check(s.begin() == ESP_OK && s.ready() && simEsp().nvsErases == 1, "a partition from another version: erased, then opened");
    check(s.setString("wifi.ssid", "home") && s.setString("wifi.pass", "home-pass"), "strings set");
    char buf[33];
    check(s.getString("wifi.ssid", buf, sizeof buf) && std::strcmp(buf, "home") == 0, "and read back");
    check(!s.getString("wifi.ssid", buf, 4) && !s.getString("wifi.ssid", buf, 0), "a buffer without room for the 0: false");
    check(s.getString("wifi.ssid", buf, 5) && std::strcmp(buf, "home") == 0, "exactly enough room");
    const uint8_t blob[300] = {1, 2, 3};
    check(s.set("tls.key", blob, sizeof blob), "a blob");
    uint8_t out[300];
    size_t n = 0;
    check(s.get("tls.key", out, sizeof out, &n) && n == 300 && out[2] == 3, "read back with its length");
    std::memset(out, 0xAA, sizeof out);
    check(!s.get("tls.key", out, 299) && out[0] == 0xAA, "too small: false, nothing written");
    check(s.has("tls.key") && s.has("wifi.ssid") && !s.has("nope"), "has()");
    check(!s.set("a.key.far.too.long", blob, 1), "a key over 15 characters: refused by NVS");
    check(s.erase("wifi.pass") && !s.has("wifi.pass") && s.erase("wifi.pass"), "erase(), and again (not there: fine)");
    simEsp().failWrites = true;
    check(!s.setString("wifi.ssid", "x"), "a write failure: false");
    simEsp().failWrites = false;
    EspIdfSettings other("other");
    check(other.begin() == ESP_OK && other.setString("k", "v"), "another namespace");
    check(s.eraseAll() && !s.has("wifi.ssid") && !s.has("tls.key"), "eraseAll(): this namespace emptied");
    char v[4];
    check(other.getString("k", v, sizeof v) && std::strcmp(v, "v") == 0, "the other untouched");
    check(simEsp().commits > 0, "writes committed");
}

int main() {
    testWifi();
    testSettings();
    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
