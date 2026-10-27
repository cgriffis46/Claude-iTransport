#pragma once
// Stand-in for ESP-IDF v5.3.2's esp_netif.h (see SimEsp32Wifi.h).
#include <cstdint>
#include <cstring>
#include "esp_err.h"
#include "SimEsp32Wifi.h"
typedef struct { uint32_t addr; } esp_ip4_addr_t;
typedef struct { uint32_t addr[4]; uint8_t zone; } esp_ip6_addr_t;
typedef struct _ip_addr { union { esp_ip6_addr_t ip6; esp_ip4_addr_t ip4; } u_addr; uint8_t type; } esp_ip_addr_t;
#define ESP_IPADDR_TYPE_V4 0U
typedef struct { esp_ip4_addr_t ip; esp_ip4_addr_t netmask; esp_ip4_addr_t gw; } esp_netif_ip_info_t;
typedef struct { esp_ip_addr_t ip; } esp_netif_dns_info_t;
typedef enum { ESP_NETIF_DNS_MAIN = 0, ESP_NETIF_DNS_BACKUP, ESP_NETIF_DNS_FALLBACK, ESP_NETIF_DNS_MAX } esp_netif_dns_type_t;
struct esp_netif_obj { bool ap; };
typedef struct esp_netif_obj esp_netif_t;
typedef enum { IP_EVENT_STA_GOT_IP, IP_EVENT_STA_LOST_IP } ip_event_t;
typedef struct { int if_index; esp_netif_t* esp_netif; esp_netif_ip_info_t ip_info; bool ip_changed; } ip_event_got_ip_t;

inline esp_err_t esp_netif_init(void) { return ESP_OK; }
inline esp_ip4_addr_t simIp4(const uint8_t* b) { esp_ip4_addr_t a; std::memcpy(&a.addr, b, 4); return a; }
inline esp_err_t esp_netif_get_ip_info(esp_netif_t* n, esp_netif_ip_info_t* out) {
    std::memset(out, 0, sizeof *out);
    SimEsp32& s = simEsp();
    if (n->ap) {
        const bool up = s.started && (s.mode == 2 || s.mode == 3);
        if (up) { out->ip = simIp4(s.apIp); const uint8_t m[4] = {255, 255, 255, 0}; out->netmask = simIp4(m); out->gw = simIp4(s.apIp); }
    } else if (s.joined) {
        out->ip = simIp4(s.staIp); out->netmask = simIp4(s.staMask); out->gw = simIp4(s.staGw);
    }
    return ESP_OK;
}
inline esp_err_t esp_netif_get_dns_info(esp_netif_t* n, esp_netif_dns_type_t, esp_netif_dns_info_t* out) {
    std::memset(out, 0, sizeof *out);
    if (!n->ap && simEsp().joined) { out->ip.type = ESP_IPADDR_TYPE_V4; out->ip.u_addr.ip4 = simIp4(simEsp().staDns); }
    return ESP_OK;
}
