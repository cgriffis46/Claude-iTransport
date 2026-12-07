#pragma once
#include "xNetInterface.h"

// A wireless interface: any iWifiDevice — an ESP-AT module over UART
// (iTransport), an ATWINC1500 over SPI (iBlockTransport), ... — with
// the same sockets and xClient as xEthernet, plus joining a network.
//
//     xWifi wifi(module);
//     wifi.begin(netConfig);                       // then start the driver thread
//     if (wifi.join("my-ssid", "passphrase", 15000)) {
//         xClient client(wifi);
//         ...
//     }
//
// linkUp()/waitLinkUp() report association.
class xWifi : public xNetInterface {
public:
    explicit xWifi(iWifiDevice& dev, const Config& cfg = Config())
        : xNetInterface(dev, cfg), wifi_(dev), scanMutex_(xSemaphoreCreateMutex()) {}
    ~xWifi() override;

    static constexpr size_t kMaxSsid = 32;
    static constexpr size_t kMaxPassphrase = 64;

    // Joins, sleeping until associated, refused, or the timeout. The
    // strings are copied. false also for an over-long SSID/passphrase.
    // Call from one thread at a time.
    bool join(const char* ssid, const char* passphrase, uint32_t timeoutMs);

    // Leaves the network, waiting up to timeoutMs for the link to drop.
    // Every connection is lost.
    void leave(uint32_t timeoutMs = 1000);

    // Scans for networks, sleeping until the module answers or timeoutMs
    // (each of the request's posting and its answer), and copies up to max
    // of them, strongest first, to out. Returns how many the scan found (at
    // most kMaxScan; more than max were found if it's larger), or -1: not
    // ready, a driver without scans, refused, or no answer in time. One
    // scan at a time: concurrent callers queue. Joined or not.
    static constexpr size_t kMaxScan = 16;
    int scan(WifiNetwork* out, size_t max, uint32_t timeoutMs);

protected:
    void handleOther(const Msg& m) override;

private:
    static constexpr EventBits_t kIfScanned = 1u << 8;   // a scan() answer is in

    void scanned(int count) override;   // driver thread

    iWifiDevice& wifi_;
    // scan(): one caller at a time (scanMutex_); answers carry the
    // request's id, as resolve()'s do. scan_ is written by the driver
    // thread only during a scan the holder of scanMutex_ asked for.
    SemaphoreHandle_t scanMutex_ = nullptr;
    uint32_t    scanSeq_ = 0;          // under scanMutex_
    uint32_t    activeScanId_ = 0;     // driver thread
    uint32_t    scanId_ = 0;           // the answer, in a critical section
    int         scanCount_ = -1;
    WifiNetwork scan_[kMaxScan];
    char ssid_[kMaxSsid + 1] = {0};
    char pass_[kMaxPassphrase + 1] = {0};
};
