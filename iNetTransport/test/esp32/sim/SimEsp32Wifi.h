#pragma once
// A simulated ESP32 Wi-Fi and NVS behind the stand-in ESP-IDF headers in
// this folder (esp_wifi.h, esp_netif.h, esp_event.h, esp_timer.h, nvs.h,
// nvs_flash.h; names and fields copied from ESP-IDF v5.3.2). What the
// simulation does is general knowledge of ESP-IDF's behaviour, not taken
// from its sources:
//   - events are queued, and delivered by deliver() as the default event
//     loop's task would, later and in order;
//   - esp_wifi_start() queues STA_START and/or AP_START for the mode;
//     changing the mode while started queues AP_START / AP_STOP;
//   - esp_wifi_connect() joins `network` when the station's SSID and
//     password match it and it is in range (STA_CONNECTED, then GOT_IP),
//     else STA_DISCONNECTED; esp_wifi_disconnect() of a joined station
//     queues STA_DISCONNECTED;
//   - esp_timer: one-shot timers fired by advanceUs();
//   - NVS: an in-memory map per namespace, blobs and strings apart.
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "esp_err.h"

struct SimEsp32 {
    struct QueuedEvent { const char* base; int32_t id; std::vector<uint8_t> data; };
    struct Handler { const char* base; int32_t id; void (*fn)(void*, const char*, int32_t, void*); void* arg; };
    struct Timer { void (*cb)(void*); void* arg; bool armed; uint64_t at; std::string name; };

    // Wi-Fi
    bool inited = false, started = false;
    int mode = 0;                         // wifi_mode_t
    std::vector<int> modes;               // every set_mode()
    std::string apSsid, apPass, staSsid, staPass;
    int apAuth = -1, staAuth = -1, apMax = 0, apSsidLen = 0, apChannel = 0;
    bool joined = false;
    int connects = 0, disconnects = 0, starts = 0, stops = 0;
    esp_err_t connectResult = ESP_OK;
    // the network around
    std::string netSsid = "home", netPass = "home-pass";
    bool inRange = true;
    uint8_t staIp[4] = {192, 168, 1, 57}, staMask[4] = {255, 255, 255, 0}, staGw[4] = {192, 168, 1, 1}, staDns[4] = {192, 168, 1, 1};
    uint8_t apIp[4] = {192, 168, 4, 1};

    std::deque<QueuedEvent> events;
    std::vector<Handler> handlers;
    std::vector<Timer> timers;
    uint64_t nowUs = 0;
    bool loopCreated = false;
    int netifs = 0;

    // NVS
    bool nvsInit = false;
    esp_err_t nvsInitResult = 0;          // the first nvs_flash_init()'s result
    int nvsErases = 0;
    std::map<std::string, std::vector<uint8_t>> blobs, strings;   // "ns/key"
    int commits = 0;
    bool failWrites = false;

    void queue(const char* base, int32_t id, const void* data = nullptr, size_t len = 0) {
        QueuedEvent e{base, id, {}};
        if (data) e.data.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
        events.push_back(e);
    }
    // Runs every queued event's handlers, including events they queue.
    int deliver() {
        int n = 0;
        while (!events.empty()) {
            QueuedEvent e = events.front();
            events.pop_front();
            for (const Handler& h : handlers) {
                if (std::strcmp(h.base, e.base) == 0 && (h.id == -1 || h.id == e.id))
                    h.fn(h.arg, e.base, e.id, e.data.empty() ? nullptr : e.data.data());
            }
            ++n;
        }
        return n;
    }
    void advanceUs(uint64_t us) {
        const uint64_t end = nowUs + us;
        for (;;) {
            Timer* next = nullptr;
            for (Timer& t : timers) if (t.armed && t.at <= end && (!next || t.at < next->at)) next = &t;
            if (!next) break;
            nowUs = next->at;
            next->armed = false;
            next->cb(next->arg);
            deliver();
        }
        nowUs = end;
    }
    bool timerArmed() const { for (const Timer& t : timers) if (t.armed) return true; return false; }
    void reset() { *this = SimEsp32(); }
};
inline SimEsp32& simEsp() { static SimEsp32 s; return s; }
