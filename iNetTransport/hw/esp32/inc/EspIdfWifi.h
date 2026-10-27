#pragma once
#include <atomic>
#include <cstdint>
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "SocketNetDevice.h"
#include "WifiProvisioner.h"

// ESP-IDF's Wi-Fi (checked against v5.3.2) as WifiProvisioner's radio: the
// station, the setup access point, or both, and what SocketNetDevice needs
// to see them. Applies a WifiProvisioner::Mode; turns ESP-IDF's events into
// Event callbacks (the station's address, the AP's clients) for the owner
// to post to its own queue and feed back to the provisioner.
//
//     EspIdfWifi::Config wc;  wc.apSsid = "DWC-bucket-1a2b";  wc.apPassword = apPass;   // 8..63
//     static EspIdfWifi wifi(wc, onWifiEvent, &queue);
//     wifi.begin();                                  // nvs_flash_init() first: Wi-Fi keeps calibration there
//     wifi.setStation(ssid, pass);                   // when there are credentials
//     wifi.apply(prov.mode());                       // and again whenever prov.changed()
//     devCfg.platform = wifi.platform();             // SocketNetDevice
//
// The AP: WPA2-PSK (the cipher CCMP, as ESP-IDF forces for WPA2), its SSID
// broadcast, at most apMaxClients, ESP-IDF's default address 192.168.4.1
// with its DHCP server. With the station too (APSTA) the AP follows the
// station's channel once that has joined (ESP-IDF's rule: one radio).
//
// The station joins when it is on and has an SSID, and after any loss
// tries again every retryMs from an esp_timer, for ever, never waiting
// anywhere. An open network only when the password is empty; otherwise
// WPA2 or better.
//
// Callbacks run in ESP-IDF's event task (or the esp_timer task): post and
// return. The SocketNetDevice platform functions are called from the
// network thread; they read ESP-IDF's netifs and this object's atomics.
class EspIdfWifi {
public:
    struct Config {
        const char* apSsid = "esp32-setup";   // 1..32 bytes; copied at begin()
        const char* apPassword = nullptr;     // 8..63 characters (WPA2-PSK); copied at begin(), or setApPassword()
        uint8_t     apChannel = 1;
        uint8_t     apMaxClients = 2;
        uint32_t    retryMs = 5000;
    };

    enum class Event : uint8_t {
        StationUp,       // value: the address, as IpAddress packs it (b[0] first byte)
        StationDown,
        ApClients,       // value: clients now
        ApUp,
        ApDown,
    };
    typedef void (*EventFn)(Event e, uint32_t value, void* ctx);

    EspIdfWifi(const Config& cfg, EventFn fn, void* ctx) : cfg_(cfg), fn_(fn), ctx_(ctx) {}

    // esp_netif_init(), the default event loop (an existing one is fine),
    // both default netifs, esp_wifi_init(), the handlers, the retry timer.
    // The radio stays off until apply(). Fails on an SSID outside 1..32
    // bytes, or an AP password given but outside 8..63 characters.
    esp_err_t begin();

    // The AP's password (copied), if it wasn't known at begin(): a device
    // making its own wants the radio running first, since ESP-IDF's RNG
    // gives true random numbers only then (esp_random.h). apply() refuses
    // an AP mode until there is one. 8..63 characters.
    esp_err_t setApPassword(const char* password);

    // The network to join (copied; an empty SSID: none). If the station is
    // on, it disconnects and joins this one.
    esp_err_t setStation(const char* ssid, const char* password);

    esp_err_t apply(WifiProvisioner::Mode mode);

    bool stationUp() const { return staIp_.load() != 0; }
    bool apUp() const { return apUp_.load(); }
    uint8_t apClients() const { return clients_.load(); }
    IpAddress stationAddress() const { return unpack(staIp_.load()); }
    IpAddress apAddress() const;

    // linkUp: the station has an address or the AP is up. address: the
    // AP's while it is up (so the station joining doesn't change it, which
    // would make SocketNetDevice drop every socket, the setup browser's
    // too), else the station's (DHCP's); the DNS server the station's.
    // Sockets bind to every address, so the web server answers on both.
    SocketNetDevice::Platform platform();

private:
    static void onWifi(void* self, esp_event_base_t base, int32_t id, void* data);
    static void onIp(void* self, esp_event_base_t base, int32_t id, void* data);
    static void retryNow(void* self);
    static bool linkUpFn(void* self);
    static bool addressFn(NetConfig& out, void* self);
    static IpAddress unpack(uint32_t v) {
        return IpAddress(static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8),
                         static_cast<uint8_t>(v));
    }
    void connectIfWanted();
    void emit(Event e, uint32_t v) { if (fn_) fn_(e, v, ctx_); }

    Config   cfg_;
    EventFn  fn_;
    void*    ctx_;
    char     apSsid_[33] = {0};
    char     apPass_[64] = {0};
    char     staSsid_[33] = {0};
    char     staPass_[65] = {0};
    esp_netif_t*       sta_ = nullptr;
    esp_netif_t*       ap_ = nullptr;
    esp_timer_handle_t retry_ = nullptr;
    bool               started_ = false;
    WifiProvisioner::Mode mode_ = WifiProvisioner::Mode::Off;
    std::atomic<bool>     staWanted_{false};
    std::atomic<uint32_t> staIp_{0};
    std::atomic<bool>     apUp_{false};
    std::atomic<uint8_t>  clients_{0};
};
