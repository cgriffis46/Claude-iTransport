#include "EspIdfSettings.h"
#include <cstring>
#include "nvs_flash.h"

EspIdfSettings::~EspIdfSettings() {
    if (open_) nvs_close(h_);
}

esp_err_t EspIdfSettings::begin() {
    if (open_) return ESP_OK;
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        e = nvs_flash_erase();
        if (e == ESP_OK) e = nvs_flash_init();
    }
    if (e != ESP_OK) return e;
    e = nvs_open(ns_, NVS_READWRITE, &h_);
    open_ = e == ESP_OK;
    return e;
}

bool EspIdfSettings::get(const char* key, void* out, size_t cap, size_t* len) {
    if (!open_ || out == nullptr) return false;
    size_t n = 0;
    if (nvs_get_blob(h_, key, nullptr, &n) != ESP_OK || n > cap) return false;   // its size first: never cut
    if (nvs_get_blob(h_, key, out, &n) != ESP_OK) return false;
    if (len) *len = n;
    return true;
}

bool EspIdfSettings::getString(const char* key, char* out, size_t cap) {
    if (!open_ || out == nullptr || cap == 0) return false;
    size_t n = 0;
    if (nvs_get_str(h_, key, nullptr, &n) != ESP_OK || n > cap) return false;    // n counts the 0
    return nvs_get_str(h_, key, out, &n) == ESP_OK;
}

bool EspIdfSettings::set(const char* key, const void* data, size_t len) {
    return open_ && nvs_set_blob(h_, key, data, len) == ESP_OK && nvs_commit(h_) == ESP_OK;
}

bool EspIdfSettings::setString(const char* key, const char* value) {
    return open_ && value != nullptr && nvs_set_str(h_, key, value) == ESP_OK && nvs_commit(h_) == ESP_OK;
}

bool EspIdfSettings::has(const char* key) {
    if (!open_) return false;
    size_t n = 0;
    return nvs_get_blob(h_, key, nullptr, &n) == ESP_OK || nvs_get_str(h_, key, nullptr, &n) == ESP_OK;
}

bool EspIdfSettings::erase(const char* key) {
    if (!open_) return false;
    const esp_err_t e = nvs_erase_key(h_, key);
    if (e != ESP_OK && e != ESP_ERR_NVS_NOT_FOUND) return false;
    return nvs_commit(h_) == ESP_OK;
}

bool EspIdfSettings::eraseAll() {
    return open_ && nvs_erase_all(h_) == ESP_OK && nvs_commit(h_) == ESP_OK;
}
