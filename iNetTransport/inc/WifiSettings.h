#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

// The network a device joins, as stored (LittleFsBlob, NVS...): what the
// Wi-Fi screen and the shell's `wifi` commands save, and what the bring-up
// joins at start.
//
// The passphrase is stored in the clear: the device must give it to the
// module to join, so it can't be hashed. Whoever can read the flash can
// read it (the same holds for any Wi-Fi device without a secure element).
// wipe() clears a copy once it has been handed over.
//
// Blob (little-endian, 103 bytes at most): "WIFI", version 1, flags
// (bit 0 autoJoin), SSID length (1..32), passphrase length (0, 8..63, or
// 64 hex digits), the SSID's bytes, the passphrase's. decode() refuses
// anything else, and leaves `out` wiped then.
struct WifiSettings {
    static constexpr size_t kMaxBlob = 4 + 1 + 1 + 1 + 1 + 32 + 64;
    static constexpr uint8_t kVersion = 1;

    char ssid[33] = {0};   // 1..32 bytes; any byte but NUL (an SSID may hold spaces, commas, UTF-8)
    char pass[65] = {0};   // empty: an open network
    bool autoJoin = true;  // join at start

    // A passphrase WPA2 accepts: 8..63 printable ASCII, or 64 hex digits
    // (the PSK itself); empty for an open network. General knowledge of
    // IEEE 802.11i's passphrase rules.
    static bool passOk(const char* p) {
        const size_t n = std::strlen(p);
        if (n == 0) return true;
        if (n == 64) {
            for (size_t i = 0; i < n; ++i) {
                const char c = p[i];
                if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
            }
            return true;
        }
        if (n < 8 || n > 63) return false;
        for (size_t i = 0; i < n; ++i)
            if (p[i] < 0x20 || p[i] > 0x7E) return false;
        return true;
    }
    static bool ssidOk(const char* s) {
        const size_t n = std::strlen(s);
        return n >= 1 && n <= 32;
    }
    bool valid() const {
        return std::memchr(ssid, 0, sizeof ssid) && std::memchr(pass, 0, sizeof pass) && ssidOk(ssid) && passOk(pass);
    }

    // false (nothing written) unless valid() and cap is enough.
    bool encode(uint8_t* out, size_t cap, size_t& len) const {
        len = 0;
        if (!valid()) return false;
        const size_t ns = std::strlen(ssid), np = std::strlen(pass);
        const size_t n = 8 + ns + np;
        if (out == nullptr || cap < n) return false;
        out[0] = 'W'; out[1] = 'I'; out[2] = 'F'; out[3] = 'I';
        out[4] = kVersion;
        out[5] = autoJoin ? 1 : 0;
        out[6] = static_cast<uint8_t>(ns);
        out[7] = static_cast<uint8_t>(np);
        std::memcpy(out + 8, ssid, ns);
        std::memcpy(out + 8 + ns, pass, np);
        len = n;
        return true;
    }

    static bool decode(const uint8_t* in, size_t len, WifiSettings& out) {
        out.wipe();
        if (in == nullptr || len < 8 || std::memcmp(in, "WIFI", 4) != 0 || in[4] != kVersion || (in[5] & ~1u)) return false;
        const size_t ns = in[6], np = in[7];
        if (len != 8 + ns + np || ns < 1 || ns > 32 || np > 64) return false;
        if (std::memchr(in + 8, 0, ns) || (np && std::memchr(in + 8 + ns, 0, np))) return false;
        std::memcpy(out.ssid, in + 8, ns);
        std::memcpy(out.pass, in + 8 + ns, np);
        out.autoJoin = (in[5] & 1) != 0;
        if (!passOk(out.pass)) { out.wipe(); return false; }
        return true;
    }

    void wipe() {
        volatile char* p = pass;
        for (size_t i = 0; i < sizeof pass; ++i) p[i] = 0;
        std::memset(ssid, 0, sizeof ssid);
        autoJoin = true;
    }
};
