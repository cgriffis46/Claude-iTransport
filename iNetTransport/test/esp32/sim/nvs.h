#pragma once
// Stand-in for ESP-IDF v5.3.2's nvs.h (see SimEsp32Wifi.h).
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "esp_err.h"
#include "SimEsp32Wifi.h"
typedef uint32_t nvs_handle_t;
typedef enum { NVS_READONLY, NVS_READWRITE } nvs_open_mode_t;
#define ESP_ERR_NVS_BASE 0x1100
#define ESP_ERR_NVS_NOT_INITIALIZED (ESP_ERR_NVS_BASE + 0x01)
#define ESP_ERR_NVS_NOT_FOUND (ESP_ERR_NVS_BASE + 0x02)
#define ESP_ERR_NVS_INVALID_LENGTH (ESP_ERR_NVS_BASE + 0x0c)
#define ESP_ERR_NVS_NO_FREE_PAGES (ESP_ERR_NVS_BASE + 0x0d)
#define ESP_ERR_NVS_NEW_VERSION_FOUND (ESP_ERR_NVS_BASE + 0x10)
// Each handle its namespace (handles 1, 2, ...).
inline std::vector<std::string>& simNvsHandles() { static std::vector<std::string> h; return h; }
inline const std::string& simNvsNs(nvs_handle_t h) { return simNvsHandles().at(h - 1); }
inline std::string simNvsKey(nvs_handle_t h, const char* k) { return simNvsNs(h) + "/" + k; }
inline esp_err_t nvs_open(const char* ns, nvs_open_mode_t, nvs_handle_t* h) {
    if (!simEsp().nvsInit) return ESP_ERR_NVS_NOT_INITIALIZED;
    simNvsHandles().push_back(ns);
    *h = static_cast<nvs_handle_t>(simNvsHandles().size());
    return ESP_OK;
}
inline void nvs_close(nvs_handle_t) {}
inline esp_err_t simNvsGet(std::map<std::string, std::vector<uint8_t>>& m, nvs_handle_t h, const char* key, void* out, size_t* len) {
    auto it = m.find(simNvsKey(h, key));
    if (it == m.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (out == nullptr) { *len = it->second.size(); return ESP_OK; }
    if (*len < it->second.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    std::memcpy(out, it->second.data(), it->second.size());
    *len = it->second.size();
    return ESP_OK;
}
inline esp_err_t nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) { return simNvsGet(simEsp().blobs, h, key, out, len); }
inline esp_err_t nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* len) { return simNvsGet(simEsp().strings, h, key, out, len); }
inline esp_err_t nvs_set_blob(nvs_handle_t h, const char* key, const void* v, size_t len) {
    if (simEsp().failWrites) return ESP_FAIL;
    if (std::strlen(key) > 15) return ESP_ERR_INVALID_ARG;   // NVS_KEY_NAME_MAX_SIZE 16, with the 0
    simEsp().strings.erase(simNvsKey(h, key));
    simEsp().blobs[simNvsKey(h, key)].assign(static_cast<const uint8_t*>(v), static_cast<const uint8_t*>(v) + len);
    return ESP_OK;
}
inline esp_err_t nvs_set_str(nvs_handle_t h, const char* key, const char* v) {
    if (simEsp().failWrites) return ESP_FAIL;
    if (std::strlen(key) > 15) return ESP_ERR_INVALID_ARG;
    simEsp().blobs.erase(simNvsKey(h, key));
    simEsp().strings[simNvsKey(h, key)].assign(v, v + std::strlen(v) + 1);   // the 0 counted, as NVS does
    return ESP_OK;
}
inline esp_err_t nvs_erase_key(nvs_handle_t h, const char* key) {
    const size_t n = simEsp().blobs.erase(simNvsKey(h, key)) + simEsp().strings.erase(simNvsKey(h, key));
    return n ? ESP_OK : ESP_ERR_NVS_NOT_FOUND;
}
inline esp_err_t nvs_erase_all(nvs_handle_t h) {
    const std::string p = simNvsNs(h) + "/";
    for (auto* m : {&simEsp().blobs, &simEsp().strings})
        for (auto it = m->begin(); it != m->end();) it = it->first.compare(0, p.size(), p) == 0 ? m->erase(it) : std::next(it);
    return ESP_OK;
}
inline esp_err_t nvs_commit(nvs_handle_t) { ++simEsp().commits; return simEsp().failWrites ? ESP_FAIL : ESP_OK; }
