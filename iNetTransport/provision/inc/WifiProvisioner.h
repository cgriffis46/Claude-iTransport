#pragma once
#include <cstddef>
#include <cstdint>

// When a Wi-Fi device runs its setup access point, as pure logic: events
// in, the radio modes out. No platform calls, nothing waits; the owner
// (hw/esp32's EspIdfWifi, say) feeds it and applies mode() whenever
// changed() says so.
//
//   No Wi-Fi credentials        the setup AP, for as long as it takes.
//   Credentials                 the station only; the AP stays off.
//   The setup gesture           the AP (with the station, if there are
//                               credentials) for setupMs, then off again.
//                               Only someone at the box can open it.
//   Holding on for resetMs      a factory reset: takeFactoryReset() says
//                               so once; the owner erases what it keeps
//                               (Wi-Fi, users), then calls credentials(false).
//
// The gesture: the button pressed within gestureWindowMs of begin() (the
// power-up) and held for setupHoldMs. Not a press at reset itself: on an
// ESP32 the BOOT button is GPIO0, a strapping pin, and held low through
// reset it starts the ROM's download mode instead of the firmware. So:
// power up, then within 10 s press and hold BOOT for 5 s. A press that
// starts later, or is let go sooner, opens nothing (it may still mean
// something else to the application, an alarm acknowledge).
//
// Setup window: setupMs (10 min) from the gesture, or from the station
// getting its address after new credentials were saved there, so the page
// can show where the device went. While a client is still on the AP when
// it ends, it is extended by setupMs again, up to maxSetupMs in all; then
// it closes regardless. With no credentials the AP never closes.
//
// Never on its own: a station that can't reach its network doesn't bring
// the AP back (the owner's choice, 2026-10-27); that takes the gesture.
//
// The owner calls poll(nowMs) at least by nextWakeMs(); every other call
// also takes the time. Times are a wrapping 32 bit ms count.
class WifiProvisioner {
public:
    enum class Mode : uint8_t { Off, Station, AccessPoint, Both };

    struct Config {
        uint32_t gestureWindowMs = 10000;
        uint32_t setupHoldMs = 5000;
        uint32_t resetHoldMs = 15000;
        uint32_t setupMs = 10u * 60u * 1000u;
        uint32_t maxSetupMs = 30u * 60u * 1000u;
    };

    WifiProvisioner() : WifiProvisioner(Config()) {}
    explicit WifiProvisioner(const Config& cfg) : cfg_(cfg) {}

    // At power-up: whether credentials are stored, and whether the button
    // reads pressed already (it can't be on an ESP32 that got this far,
    // but another board may have no strapping on it: then the press is
    // taken as starting now).
    void begin(uint32_t nowMs, bool haveCredentials, bool buttonDown);

    // The button, debounced by the caller (or not: a bounce on press only
    // restarts the hold; one on release ends it, as it should).
    void button(bool down, uint32_t nowMs);

    // Credentials saved (true) or erased (false), from the setup page or
    // a factory reset.
    void credentials(bool have, uint32_t nowMs);

    // The station got an address (true) or lost it (false).
    void stationUp(bool up, uint32_t nowMs);

    // Clients associated to the AP now.
    void apClients(uint8_t count, uint32_t nowMs);

    void poll(uint32_t nowMs);
    // ms until poll() has something to do; 0xFFFFFFFF for nothing pending.
    uint32_t nextWakeMs(uint32_t nowMs) const;

    Mode mode() const { return mode_; }
    bool apOn() const { return mode_ == Mode::AccessPoint || mode_ == Mode::Both; }
    bool stationOn() const { return mode_ == Mode::Station || mode_ == Mode::Both; }
    // True once after mode() changed.
    bool changed() { const bool c = changed_; changed_ = false; return c; }
    // True once after the button was held for resetHoldMs.
    bool takeFactoryReset() { const bool r = reset_; reset_ = false; return r; }

    bool haveCredentials() const { return creds_; }
    bool setupOpen() const { return setup_; }          // the timed setup window (not the no-credentials AP)
    // While the button is being held as a gesture: an application that
    // also uses the button can hold back its own meaning until release.
    bool gestureInProgress() const { return holding_; }
    // ms the setup window has left (0 when not open).
    uint32_t setupLeftMs(uint32_t nowMs) const;

    struct Stats {
        uint32_t setups;      // windows opened by the gesture
        uint32_t resets;      // factory resets asked for
        uint32_t extended;    // windows extended for a client still on the AP
    };
    const Stats& stats() const { return stats_; }

private:
    void openSetup(uint32_t nowMs);
    void update();
    static bool reached(uint32_t nowMs, uint32_t at) { return static_cast<int32_t>(nowMs - at) >= 0; }

    Config   cfg_;
    Mode     mode_ = Mode::Off;
    bool     changed_ = false, reset_ = false;
    bool     started_ = false;
    bool     creds_ = false, staUp_ = false;
    bool     setup_ = false;            // the timed window is open
    bool     waitAddress_ = false;      // credentials saved during setup: the window starts at the address
    bool     holding_ = false;          // a gesture press is down
    bool     setupDone_ = false, resetDone_ = false;   // for this press
    uint8_t  clients_ = 0;
    uint32_t begun_ = 0, pressAt_ = 0, setupStart_ = 0, setupEnd_ = 0;
    Stats    stats_ = {0, 0, 0};
};

// A password for the setup AP, made once at first start and kept (and
// printed on the console, for a label on the box): `chars` characters
// from 56 that can't be mistaken for one another on a label (no 0/O,
// 1/l/I), each uniformly chosen (bytes of 224 or more are thrown away),
// then a 0; out needs chars + 1 bytes. 12 characters are about 70 bits.
// random: cryptographic quality (the hardware RNG). false: random failed,
// chars outside 8..63 (WPA2-PSK's range), or no room.
namespace provision {
static constexpr char kPasswordAlphabet[] = "23456789abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ";
bool makePassword(char* out, size_t cap, size_t chars, bool (*random)(uint8_t* buf, size_t len, void* ctx), void* ctx);
}  // namespace provision
