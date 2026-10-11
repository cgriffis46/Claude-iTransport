#pragma once
#include <cstring>
#include "AesCmac.h"
#include "WirelessSafetyFrame.h"

// The paired key for a wireless safety device: AES-CMAC (RFC 4493)
// with a 16 byte key, the first 8 bytes of the tag. Uses iRadio's
// header-only AesCmac (iRadio/crypto/inc must be on the include path).
// That AES is table based and not hardened against side channels; it
// is the same code the LoRaWAN MAC uses.
//
// Each transmitter has its own key, put into it and into the
// controller when they are paired (how: not built yet). The key
// schedule is done once, here; compute() is not reentrant (one task
// at a time, as the receivers are polled from the safety task).
class AesCmacSafetyMac : public wsafe::iSafetyMac {
public:
    explicit AesCmacSafetyMac(const uint8_t key[16]) : cmac_(key) {}

    void compute(const uint8_t* data, size_t len, uint8_t tag[wsafe::kMacLen]) const override {
        uint8_t full[16];
        cmac_.start();
        cmac_.update(data, len);
        cmac_.finish(full);
        std::memcpy(tag, full, wsafe::kMacLen);
    }

private:
    mutable AesCmac cmac_;
};
