#pragma once
// Stand-in for ESP-IDF v5.3.2's esp_wifi.h, esp_wifi_types_generic.h and
// esp_wifi_default.h: the types, fields and calls EspIdfWifi uses, as
// v5.3.2 declares them (see SimEsp32Wifi.h for what the simulation does).
#include <cstdint>
#include <cstring>
#include <string>
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "SimEsp32Wifi.h"

typedef enum { WIFI_MODE_NULL = 0, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA, WIFI_MODE_NAN, WIFI_MODE_MAX } wifi_mode_t;
typedef enum { WIFI_IF_STA = 0, WIFI_IF_AP = 1, WIFI_IF_MAX } wifi_interface_t;
typedef enum { WIFI_AUTH_OPEN = 0, WIFI_AUTH_WEP, WIFI_AUTH_WPA_PSK, WIFI_AUTH_WPA2_PSK, WIFI_AUTH_WPA_WPA2_PSK } wifi_auth_mode_t;
typedef enum { WIFI_CIPHER_TYPE_NONE = 0 } wifi_cipher_type_t;
typedef enum { WPA3_SAE_PWE_UNSPECIFIED = 0 } wifi_sae_pwe_method_t;
typedef struct { bool capable; bool required; } wifi_pmf_config_t;
typedef struct { int8_t rssi; wifi_auth_mode_t authmode; } wifi_scan_threshold_t;
typedef struct {
    uint8_t ssid[32]; uint8_t password[64]; uint8_t ssid_len; uint8_t channel; wifi_auth_mode_t authmode;
    uint8_t ssid_hidden; uint8_t max_connection; uint16_t beacon_interval; uint8_t csa_count; uint8_t dtim_period;
    wifi_cipher_type_t pairwise_cipher; bool ftm_responder; wifi_pmf_config_t pmf_cfg; wifi_sae_pwe_method_t sae_pwe_h2e;
} wifi_ap_config_t;
typedef struct {
    uint8_t ssid[32]; uint8_t password[64]; int scan_method; bool bssid_set; uint8_t bssid[6]; uint8_t channel;
    uint16_t listen_interval; int sort_method; wifi_scan_threshold_t threshold; wifi_pmf_config_t pmf_cfg;
} wifi_sta_config_t;
typedef union { wifi_ap_config_t ap; wifi_sta_config_t sta; } wifi_config_t;
typedef struct { int magic; } wifi_init_config_t;
#define WIFI_INIT_CONFIG_DEFAULT() { 0x1F2F3F4F }
typedef enum {
    WIFI_EVENT_WIFI_READY = 0, WIFI_EVENT_SCAN_DONE, WIFI_EVENT_STA_START, WIFI_EVENT_STA_STOP,
    WIFI_EVENT_STA_CONNECTED, WIFI_EVENT_STA_DISCONNECTED, WIFI_EVENT_STA_AUTHMODE_CHANGE,
    WIFI_EVENT_AP_START = 12, WIFI_EVENT_AP_STOP, WIFI_EVENT_AP_STACONNECTED, WIFI_EVENT_AP_STADISCONNECTED,
} wifi_event_t;
typedef struct { uint8_t ssid[32]; uint8_t ssid_len; uint8_t bssid[6]; uint8_t reason; int8_t rssi; } wifi_event_sta_disconnected_t;
typedef struct { uint8_t mac[6]; uint8_t aid; bool is_mesh_child; } wifi_event_ap_staconnected_t;
typedef struct { uint8_t mac[6]; uint8_t aid; bool is_mesh_child; uint16_t reason; } wifi_event_ap_stadisconnected_t;

inline esp_netif_t* esp_netif_create_default_wifi_sta(void) { static esp_netif_t n{false}; ++simEsp().netifs; return &n; }
inline esp_netif_t* esp_netif_create_default_wifi_ap(void) { static esp_netif_t n{true}; ++simEsp().netifs; return &n; }
inline esp_err_t esp_wifi_init(const wifi_init_config_t* c) {
    if (c == nullptr || c->magic != 0x1F2F3F4F) return ESP_ERR_INVALID_ARG;
    simEsp().inited = true;
    return ESP_OK;
}
inline bool simHasAp(int m) { return m == WIFI_MODE_AP || m == WIFI_MODE_APSTA; }
inline bool simHasSta(int m) { return m == WIFI_MODE_STA || m == WIFI_MODE_APSTA; }
inline void simLeave(uint8_t reason) {
    SimEsp32& s = simEsp();
    const bool was = s.joined;
    s.joined = false;
    wifi_event_sta_disconnected_t d{};
    d.reason = reason;
    s.queue(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &d, sizeof d);
    if (was) s.queue(IP_EVENT, IP_EVENT_STA_LOST_IP);
}
inline esp_err_t esp_wifi_set_mode(wifi_mode_t m) {
    SimEsp32& s = simEsp();
    if (!s.inited) return ESP_ERR_INVALID_STATE;
    const int old = s.mode;
    s.mode = m;
    s.modes.push_back(m);
    if (s.started) {
        if (simHasAp(m) && !simHasAp(old)) s.queue(WIFI_EVENT, WIFI_EVENT_AP_START);
        if (!simHasAp(m) && simHasAp(old)) s.queue(WIFI_EVENT, WIFI_EVENT_AP_STOP);
        if (!simHasSta(m) && simHasSta(old) && s.joined) simLeave(8);
    }
    return ESP_OK;
}
inline esp_err_t esp_wifi_set_config(wifi_interface_t i, wifi_config_t* c) {
    SimEsp32& s = simEsp();
    if (!s.inited) return ESP_ERR_INVALID_STATE;
    if (i == WIFI_IF_AP) {
        const size_t n = c->ap.ssid_len ? c->ap.ssid_len : strnlen(reinterpret_cast<const char*>(c->ap.ssid), 32);
        s.apSsid.assign(reinterpret_cast<const char*>(c->ap.ssid), n);
        s.apSsidLen = c->ap.ssid_len;
        s.apPass.assign(reinterpret_cast<const char*>(c->ap.password), strnlen(reinterpret_cast<const char*>(c->ap.password), 64));
        s.apAuth = c->ap.authmode;
        s.apMax = c->ap.max_connection;
        s.apChannel = c->ap.channel;
        if (s.apAuth == WIFI_AUTH_WPA2_PSK && s.apPass.size() < 8) return ESP_ERR_INVALID_ARG;   // ESP-IDF refuses too (general knowledge)
    } else {
        s.staSsid.assign(reinterpret_cast<const char*>(c->sta.ssid), strnlen(reinterpret_cast<const char*>(c->sta.ssid), 32));
        s.staPass.assign(reinterpret_cast<const char*>(c->sta.password), strnlen(reinterpret_cast<const char*>(c->sta.password), 64));
        s.staAuth = c->sta.threshold.authmode;
    }
    return ESP_OK;
}
inline esp_err_t esp_wifi_start(void) {
    SimEsp32& s = simEsp();
    if (!s.inited) return ESP_ERR_INVALID_STATE;
    s.started = true;
    ++s.starts;
    if (simHasSta(s.mode)) s.queue(WIFI_EVENT, WIFI_EVENT_STA_START);
    if (simHasAp(s.mode)) s.queue(WIFI_EVENT, WIFI_EVENT_AP_START);
    return ESP_OK;
}
inline esp_err_t esp_wifi_stop(void) {
    SimEsp32& s = simEsp();
    ++s.stops;
    if (s.joined) simLeave(8);
    if (simHasSta(s.mode)) s.queue(WIFI_EVENT, WIFI_EVENT_STA_STOP);
    if (simHasAp(s.mode)) s.queue(WIFI_EVENT, WIFI_EVENT_AP_STOP);
    s.started = false;
    return ESP_OK;
}
inline esp_err_t esp_wifi_connect(void) {
    SimEsp32& s = simEsp();
    ++s.connects;
    if (!s.started || !simHasSta(s.mode)) return ESP_ERR_INVALID_STATE;
    if (s.connectResult != ESP_OK) return s.connectResult;
    if (s.inRange && s.staSsid == s.netSsid && s.staPass == s.netPass) {
        s.joined = true;
        s.queue(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED);
        ip_event_got_ip_t g{};
        g.ip_info.ip = simIp4(s.staIp);
        g.ip_info.netmask = simIp4(s.staMask);
        g.ip_info.gw = simIp4(s.staGw);
        s.queue(IP_EVENT, IP_EVENT_STA_GOT_IP, &g, sizeof g);
    } else {
        simLeave(s.inRange && s.staSsid == s.netSsid ? 15 : 201);   // 4-way handshake timeout / no AP found
    }
    return ESP_OK;
}
inline esp_err_t esp_wifi_disconnect(void) {
    SimEsp32& s = simEsp();
    ++s.disconnects;
    if (s.joined) simLeave(8);
    return ESP_OK;
}
// The test's hands: a client joins or leaves the AP; the network goes away.
inline void simApClient(bool join) {
    if (join) { wifi_event_ap_staconnected_t e{}; simEsp().queue(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED, &e, sizeof e); }
    else { wifi_event_ap_stadisconnected_t e{}; simEsp().queue(WIFI_EVENT, WIFI_EVENT_AP_STADISCONNECTED, &e, sizeof e); }
}
inline void simNetworkGone() { simEsp().inRange = false; if (simEsp().joined) simLeave(200); }
