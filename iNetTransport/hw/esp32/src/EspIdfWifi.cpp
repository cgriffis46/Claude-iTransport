#include "EspIdfWifi.h"
#include <cstring>
#include "esp_wifi.h"

namespace {

typedef WifiProvisioner::Mode Mode;

bool hasAp(Mode m) { return m == Mode::AccessPoint || m == Mode::Both; }
bool hasSta(Mode m) { return m == Mode::Station || m == Mode::Both; }

// esp_ip4_addr_t keeps the address in network order: its first byte in
// memory is the first octet.
uint32_t pack(const esp_ip4_addr_t& a) {
    uint8_t b[4];
    std::memcpy(b, &a.addr, 4);
    return (static_cast<uint32_t>(b[0]) << 24) | (static_cast<uint32_t>(b[1]) << 16) |
           (static_cast<uint32_t>(b[2]) << 8) | b[3];
}

IpAddress fromEsp(const esp_ip4_addr_t& a) {
    IpAddress ip;
    std::memcpy(ip.b, &a.addr, 4);
    return ip;
}

}  // namespace

esp_err_t EspIdfWifi::begin() {
    const size_t ns = cfg_.apSsid ? std::strlen(cfg_.apSsid) : 0;
    if (ns < 1 || ns > 32) return ESP_ERR_INVALID_ARG;
    std::memcpy(apSsid_, cfg_.apSsid, ns);
    if (cfg_.apPassword != nullptr && setApPassword(cfg_.apPassword) != ESP_OK) return ESP_ERR_INVALID_ARG;

    esp_err_t e = esp_netif_init();
    if (e != ESP_OK) return e;
    e = esp_event_loop_create_default();
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) return e;   // INVALID_STATE: it exists already
    sta_ = esp_netif_create_default_wifi_sta();
    ap_ = esp_netif_create_default_wifi_ap();
    if (sta_ == nullptr || ap_ == nullptr) return ESP_FAIL;

    esp_timer_create_args_t ta;
    std::memset(&ta, 0, sizeof ta);
    ta.callback = retryNow;
    ta.arg = this;
    ta.dispatch_method = ESP_TIMER_TASK;
    ta.name = "wifi-retry";
    e = esp_timer_create(&ta, &retry_);
    if (e != ESP_OK) return e;

    wifi_init_config_t wc = WIFI_INIT_CONFIG_DEFAULT();
    e = esp_wifi_init(&wc);
    if (e != ESP_OK) return e;
    e = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, onWifi, this, nullptr);
    if (e == ESP_OK) e = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID, onIp, this, nullptr);
    return e;
}

esp_err_t EspIdfWifi::setApPassword(const char* password) {
    const size_t np = password ? std::strlen(password) : 0;
    if (np < 8 || np > 63) return ESP_ERR_INVALID_ARG;
    std::memset(apPass_, 0, sizeof apPass_);
    std::memcpy(apPass_, password, np);
    return ESP_OK;
}

esp_err_t EspIdfWifi::setStation(const char* ssid, const char* password) {
    const size_t ns = ssid ? std::strlen(ssid) : 0;
    const size_t np = password ? std::strlen(password) : 0;
    if (ns > 32 || np > 64) return ESP_ERR_INVALID_ARG;
    std::memset(staSsid_, 0, sizeof staSsid_);
    std::memset(staPass_, 0, sizeof staPass_);
    if (ns) std::memcpy(staSsid_, ssid, ns);
    if (np) std::memcpy(staPass_, password, np);
    if (!started_ || !hasSta(mode_)) return ESP_OK;

    wifi_config_t c;
    std::memset(&c, 0, sizeof c);
    std::memcpy(c.sta.ssid, staSsid_, ns);
    if (np) std::memcpy(c.sta.password, staPass_, np);
    c.sta.threshold.authmode = np ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    // A change of network: leave this one (its disconnect event brings the
    // retry), then join the new one now if there's nothing to leave.
    esp_wifi_disconnect();
    const esp_err_t e = esp_wifi_set_config(WIFI_IF_STA, &c);
    if (e != ESP_OK) return e;
    connectIfWanted();
    return ESP_OK;
}

esp_err_t EspIdfWifi::apply(Mode mode) {
    if (mode == Mode::Off) {
        staWanted_ = false;
        if (retry_) esp_timer_stop(retry_);
        if (started_) esp_wifi_stop();
        started_ = false;
        mode_ = mode;
        if (staIp_.exchange(0) != 0) emit(Event::StationDown, 0);
        if (apUp_.exchange(false)) emit(Event::ApDown, 0);
        clients_ = 0;
        return ESP_OK;
    }
    if (hasAp(mode) && apPass_[0] == 0) return ESP_ERR_INVALID_STATE;   // no AP password yet
    const wifi_mode_t wm = mode == Mode::Station ? WIFI_MODE_STA : mode == Mode::AccessPoint ? WIFI_MODE_AP : WIFI_MODE_APSTA;
    esp_err_t e = esp_wifi_set_mode(wm);
    if (e != ESP_OK) return e;
    if (hasAp(mode)) {
        wifi_config_t c;
        std::memset(&c, 0, sizeof c);
        const size_t ns = std::strlen(apSsid_);
        std::memcpy(c.ap.ssid, apSsid_, ns);
        c.ap.ssid_len = static_cast<uint8_t>(ns);
        std::memcpy(c.ap.password, apPass_, std::strlen(apPass_));
        c.ap.channel = cfg_.apChannel;
        c.ap.authmode = WIFI_AUTH_WPA2_PSK;
        c.ap.max_connection = cfg_.apMaxClients;
        c.ap.pmf_cfg.required = false;
        e = esp_wifi_set_config(WIFI_IF_AP, &c);
        if (e != ESP_OK) return e;
    }
    if (hasSta(mode)) {
        wifi_config_t c;
        std::memset(&c, 0, sizeof c);
        const size_t ns = std::strlen(staSsid_), np = std::strlen(staPass_);
        std::memcpy(c.sta.ssid, staSsid_, ns);
        if (np) std::memcpy(c.sta.password, staPass_, np);
        c.sta.threshold.authmode = np ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        e = esp_wifi_set_config(WIFI_IF_STA, &c);
        if (e != ESP_OK) return e;
    }
    const bool hadSta = started_ && hasSta(mode_);
    staWanted_ = hasSta(mode);
    if (!staWanted_ && retry_) esp_timer_stop(retry_);
    mode_ = mode;
    if (!started_) {
        e = esp_wifi_start();           // its STA_START event joins
        if (e != ESP_OK) return e;
        started_ = true;
    } else if (staWanted_ && !hadSta) {
        connectIfWanted();              // the station added to a running AP: no STA_START comes
    }
    if (!staWanted_ && staIp_.exchange(0) != 0) emit(Event::StationDown, 0);
    return ESP_OK;
}

void EspIdfWifi::connectIfWanted() {
    if (!started_ || !staWanted_ || staSsid_[0] == 0) return;
    if (esp_wifi_connect() != ESP_OK && retry_) {
        esp_timer_stop(retry_);
        esp_timer_start_once(retry_, static_cast<uint64_t>(cfg_.retryMs) * 1000u);
    }
}

void EspIdfWifi::retryNow(void* self) { static_cast<EspIdfWifi*>(self)->connectIfWanted(); }

void EspIdfWifi::onWifi(void* self, esp_event_base_t, int32_t id, void*) {
    EspIdfWifi& w = *static_cast<EspIdfWifi*>(self);
    switch (id) {
    case WIFI_EVENT_STA_START:
        w.connectIfWanted();
        break;
    case WIFI_EVENT_STA_DISCONNECTED:
        if (w.staIp_.exchange(0) != 0) w.emit(Event::StationDown, 0);
        if (w.staWanted_ && w.retry_) {
            esp_timer_stop(w.retry_);   // not running is fine
            esp_timer_start_once(w.retry_, static_cast<uint64_t>(w.cfg_.retryMs) * 1000u);
        }
        break;
    case WIFI_EVENT_AP_START:
        w.apUp_ = true;
        w.emit(Event::ApUp, 0);
        break;
    case WIFI_EVENT_AP_STOP:
        w.apUp_ = false;
        w.clients_ = 0;
        w.emit(Event::ApDown, 0);
        w.emit(Event::ApClients, 0);
        break;
    case WIFI_EVENT_AP_STACONNECTED:
        if (w.clients_ < 255) ++w.clients_;
        w.emit(Event::ApClients, w.clients_);
        break;
    case WIFI_EVENT_AP_STADISCONNECTED:
        if (w.clients_ > 0) --w.clients_;
        w.emit(Event::ApClients, w.clients_);
        break;
    default:
        break;
    }
}

void EspIdfWifi::onIp(void* self, esp_event_base_t, int32_t id, void* data) {
    EspIdfWifi& w = *static_cast<EspIdfWifi*>(self);
    if (id == IP_EVENT_STA_GOT_IP && data != nullptr) {
        const ip_event_got_ip_t* g = static_cast<const ip_event_got_ip_t*>(data);
        const uint32_t ip = pack(g->ip_info.ip);
        w.staIp_ = ip;
        w.emit(Event::StationUp, ip);
    } else if (id == IP_EVENT_STA_LOST_IP) {
        if (w.staIp_.exchange(0) != 0) w.emit(Event::StationDown, 0);
    }
}

IpAddress EspIdfWifi::apAddress() const {
    esp_netif_ip_info_t info;
    if (ap_ == nullptr || esp_netif_get_ip_info(ap_, &info) != ESP_OK) return IpAddress();
    return fromEsp(info.ip);
}

bool EspIdfWifi::linkUpFn(void* self) {
    const EspIdfWifi& w = *static_cast<const EspIdfWifi*>(self);
    return w.stationUp() || w.apUp();
}

bool EspIdfWifi::addressFn(NetConfig& out, void* self) {
    EspIdfWifi& w = *static_cast<EspIdfWifi*>(self);
    esp_netif_ip_info_t sta, ap;
    const bool haveSta = w.stationUp() && w.sta_ && esp_netif_get_ip_info(w.sta_, &sta) == ESP_OK && sta.ip.addr != 0;
    const bool haveAp = w.apUp() && w.ap_ && esp_netif_get_ip_info(w.ap_, &ap) == ESP_OK && ap.ip.addr != 0;
    if (!haveSta && !haveAp) return false;
    // While the AP is up its address is the one reported, station or not:
    // SocketNetDevice drops every socket when the address changes, and the
    // station joining mid-setup must not cut off the browser on the AP.
    // (Sockets are bound to every address, so both sides are served.)
    const esp_netif_ip_info_t& use = haveAp ? ap : sta;
    out.ip = fromEsp(use.ip);
    out.subnet = fromEsp(use.netmask);
    out.gateway = haveAp ? IpAddress() : fromEsp(sta.gw);
    out.dns = IpAddress();
    esp_netif_dns_info_t dns;
    if (haveSta && esp_netif_get_dns_info(w.sta_, ESP_NETIF_DNS_MAIN, &dns) == ESP_OK &&
        dns.ip.type == ESP_IPADDR_TYPE_V4 && dns.ip.u_addr.ip4.addr != 0)
        out.dns = fromEsp(dns.ip.u_addr.ip4);
    return true;
}

SocketNetDevice::Platform EspIdfWifi::platform() {
    SocketNetDevice::Platform p;
    p.linkUp = linkUpFn;
    p.address = addressFn;
    p.ctx = this;
    return p;
}
