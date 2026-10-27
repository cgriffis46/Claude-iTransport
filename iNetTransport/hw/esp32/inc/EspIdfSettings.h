#pragma once
#include <cstddef>
#include "esp_err.h"
#include "nvs.h"

// A device's few settings in ESP-IDF's NVS (checked against v5.3.2): Wi-Fi
// credentials, web users, the setup AP's password, the TLS key and
// certificate. One namespace; each value a blob or a string under a key
// of at most 15 characters. Every set() commits before it returns.
//
//     static EspIdfSettings settings("bucket");
//     settings.begin();                                  // nvs_flash_init() + open
//     char ssid[33];
//     if (settings.getString("wifi.ssid", ssid, sizeof ssid)) ...
//
// begin() erases the whole NVS partition when ESP-IDF says it must
// (ESP_ERR_NVS_NO_FREE_PAGES, ESP_ERR_NVS_NEW_VERSION_FOUND, as ESP-IDF's
// examples do): the settings are lost then, and the device starts as new.
// NVS is in the clear unless flash encryption and NVS encryption are on
// (ESP-IDF's options, off by default): anyone with the board and a USB
// cable can read the Wi-Fi password and the TLS key. Passwords of web users
// are only PBKDF2 hashes.
//
// Blocking: flash writes take ms; call from a thread that may wait (the
// setup page's handler), never an interrupt. NVS handles are thread-safe.
class EspIdfSettings {
public:
    explicit EspIdfSettings(const char* ns) : ns_(ns) {}
    ~EspIdfSettings();
    EspIdfSettings(const EspIdfSettings&) = delete;
    EspIdfSettings& operator=(const EspIdfSettings&) = delete;

    esp_err_t begin();
    bool ready() const { return open_; }

    // false: not there, too big for cap (nothing written then), or NVS failed.
    bool get(const char* key, void* out, size_t cap, size_t* len = nullptr);
    bool getString(const char* key, char* out, size_t cap);
    bool set(const char* key, const void* data, size_t len);
    bool setString(const char* key, const char* value);
    bool has(const char* key);
    bool erase(const char* key);     // true if gone (or never there)
    bool eraseAll();                 // this namespace only

private:
    const char*  ns_;
    nvs_handle_t h_ = 0;
    bool         open_ = false;
};
