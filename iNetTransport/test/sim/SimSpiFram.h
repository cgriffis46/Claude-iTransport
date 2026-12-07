// SimSpiFram: an SPI FRAM (Fujitsu MB85RS / Cypress FM25V command set) as an
// iBlockTransport, for SpiFram and NvRamBlobStore tests.
//
// Modelled (from Adafruit_FRAM_SPI's opcodes and general knowledge of the
// datasheets; not read here):
//  - WREN 06h sets WEL; WRITE 02h and WRSR 01h need it, and CS rising after
//    either clears it. WRITE without WEL changes nothing (counted).
//  - RDSR 05h: WPEN (bit 7), BP1 (3), BP0 (2), WEL (1). WRSR writes bits
//    7, 3, 2 unless WPEN is set and the WP pin is low (`wpPinLow`).
//  - Block protection: BP=01 the upper quarter, 10 the upper half, 11 all
//    (bytes written there are dropped and counted).
//  - READ 03h / WRITE 02h with 2-byte addresses up to 64 KB, 3 above; the
//    address wraps at the end of the array, as the parts do.
//  - RDID 9Fh: `id` (9 bytes), the rest 0.
//  - faults: absent (reads 0xFF, nothing happens), `refuse` transfers
//    refused before one is taken, `failNext` transfers failing, `busyPolls`
//    isBusy() polls each transfer takes, and a power cut after `cutAfter`
//    bytes have landed in the array or the status register: that byte
//    lands, nothing after it until powerOn().
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include "iBlockTransport.h"

class SimSpiFram : public iBlockTransport {
public:
    SimSpiFram(uint32_t size, const uint8_t (&rdid)[9]) : mem(size, 0) {
        std::memcpy(id, rdid, 9);
    }

    std::vector<uint8_t> mem;
    uint8_t id[9];
    uint8_t sr = 0;           // WPEN, BP1, BP0 (WEL kept apart)
    bool    wel = false;
    bool    wpPinLow = false;
    bool    absent = false;
    int     refuse = 0;
    int     failNext = 0;
    int     busyPolls = 0;
    long    cutAfter = -1;
    bool    dead = false;

    // what happened
    int  transfers = 0, writes = 0, writesWithoutWel = 0, protectedBytes = 0, statusWrites = 0;
    long bytesWritten = 0;

    void powerOn() {
        dead = false;
        cutAfter = -1;
        wel = false;
    }

    bool beginWrite(const uint8_t* header, uint8_t headerLen, const uint8_t* data, size_t len) override {
        return begin(header, headerLen, data, nullptr, len);
    }
    bool beginRead(const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len) override {
        return begin(header, headerLen, nullptr, data, len);
    }
    bool isBusy() const override {
        if (busyLeft_ > 0) { --busyLeft_; return true; }
        return false;
    }
    bool lastOpFailed() const override { return failed_; }

private:
    uint8_t addrBytes() const { return mem.size() > 65536 ? 3 : 2; }

    bool protectedAt(uint32_t a) const {
        const uint32_t n = static_cast<uint32_t>(mem.size());
        switch ((sr >> 2) & 3) {
            case 1: return a >= n - n / 4;
            case 2: return a >= n / 2;
            case 3: return true;
        }
        return false;
    }

    // One byte landing in the array or the register; false once power is cut.
    bool land() {
        if (dead) return false;
        if (cutAfter == 0) { dead = true; return false; }
        if (cutAfter > 0) --cutAfter;
        ++bytesWritten;
        return true;
    }

    bool begin(const uint8_t* h, uint8_t hl, const uint8_t* wdata, uint8_t* rdata, size_t len) {
        if (refuse > 0) { --refuse; return false; }
        ++transfers;
        busyLeft_ = busyPolls;
        failed_ = false;
        if (failNext > 0) { --failNext; failed_ = true; return true; }
        if (rdata) std::memset(rdata, absent || dead ? 0xFF : 0x00, len);
        if (absent || dead || hl == 0) return true;

        // header and data as one byte stream after the opcode
        std::vector<uint8_t> in(h + 1, h + hl);
        if (wdata) in.insert(in.end(), wdata, wdata + len);
        const uint8_t op = h[0];
        const uint8_t ab = addrBytes();
        const uint32_t n = static_cast<uint32_t>(mem.size());
        auto addrOf = [&]() {
            uint32_t a = 0;
            for (uint8_t i = 0; i < ab && i < in.size(); ++i) a = (a << 8) | in[i];
            return a % n;
        };
        switch (op) {
            case 0x06: wel = true; break;
            case 0x04: wel = false; break;
            case 0x05:
                if (rdata && len > 0) rdata[0] = static_cast<uint8_t>(sr | (wel ? 2 : 0));
                break;
            case 0x9F:
                if (rdata) for (size_t i = 0; i < len && i < 9; ++i) rdata[i] = id[i];
                break;
            case 0x01:
                if (wel && !in.empty() && !((sr & 0x80) && wpPinLow)) {
                    if (land()) { sr = static_cast<uint8_t>(in[0] & 0x8C); ++statusWrites; }
                }
                wel = false;
                break;
            case 0x03: {
                if (!rdata || in.size() < ab) break;
                uint32_t a = addrOf();
                const size_t skip = hl - 1 - ab;   // header bytes past the address read nothing
                for (size_t i = 0; i < len; ++i) {
                    if (i >= skip) rdata[i - skip] = mem[a];
                    a = (a + 1) % n;
                }
                // (SpiFram's headers are exactly op + address: skip is 0)
                break;
            }
            case 0x02: {
                ++writes;
                if (!wel) { ++writesWithoutWel; break; }
                if (in.size() < ab) { wel = false; break; }
                uint32_t a = addrOf();
                for (size_t i = ab; i < in.size(); ++i) {
                    if (protectedAt(a)) ++protectedBytes;
                    else if (land()) mem[a] = in[i];
                    else break;
                    a = (a + 1) % n;
                }
                wel = false;
                break;
            }
            default: break;
        }
        return true;
    }

    mutable int busyLeft_ = 0;
    bool        failed_ = false;
};
