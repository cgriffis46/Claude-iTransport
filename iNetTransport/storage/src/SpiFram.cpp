#include "SpiFram.h"

namespace {
// Adafruit_FRAM_SPI's opcodes.
constexpr uint8_t kWriteEnable = 0x06;
constexpr uint8_t kReadStatus = 0x05;
constexpr uint8_t kWriteStatus = 0x01;
constexpr uint8_t kRead = 0x03;
constexpr uint8_t kWrite = 0x02;
constexpr uint8_t kReadId = 0x9F;
// Status register: WEL bit 1, BP0 bit 2, BP1 bit 3, WPEN bit 7 (general
// knowledge of the MB85RS/FM25 datasheets, the same as SPI EEPROMs).
constexpr uint8_t kStatusWel = 0x02;
constexpr uint8_t kStatusProtect = 0x8C;   // WPEN, BP1, BP0

struct Known {
    uint8_t  manufacturer;
    uint16_t product;
    uint32_t size;
};
// From Adafruit_FRAM_SPI's _supported_devices (Fujitsu 0x04, Lapis 0xAE:
// manufacturer, then 0x7F or not, then two product bytes; see sizeFromId()).
const Known kKnown[] = {
    {0x04, 0x0101, 2u * 1024},     // MB85RS16
    {0x04, 0x0302, 8u * 1024},     // MB85RS64V
    {0x04, 0x2302, 8u * 1024},     // MB85RS64VY
    {0x04, 0x2303, 8u * 1024},     // MB85RS64T
    {0x04, 0x2503, 32u * 1024},    // MB85RS256TY
    {0x04, 0x2703, 128u * 1024},   // MB85RS1MT
    {0x04, 0x4803, 256u * 1024},   // MB85RS2MTA
    {0x04, 0x2803, 256u * 1024},   // MB85RS2MT
    {0x04, 0x4903, 512u * 1024},   // MB85RS4MT
    {0x04, 0x490B, 512u * 1024},   // MB85RS4MTY
    {0xAE, 0x8305, 8u * 1024},     // Lapis MR45V064B
};
}  // namespace

uint32_t SpiFram::sizeFromId(const uint8_t* id) {
    // Cypress/Infineon: six continuation codes, then C2 and the device ID
    // (FM25V02: 7F 7F 7F 7F 7F 7F C2 22 00, from Adafruit's comment).
    bool cypress = id[6] == 0xC2;
    for (int i = 0; i < 6; ++i) cypress = cypress && id[i] == 0x7F;
    if (cypress) {
        const uint16_t dev = static_cast<uint16_t>((id[7] << 8) | id[8]);
        return dev == 0x2200 ? 32u * 1024 : 0;   // FM25V02
    }
    // Fujitsu: manufacturer, 7F, product (2 bytes); others without the 7F
    // (Adafruit's getDeviceID()).
    const uint8_t m = id[0];
    const uint16_t p = id[1] == 0x7F ? static_cast<uint16_t>((id[2] << 8) | id[3])
                                     : static_cast<uint16_t>((id[1] << 8) | id[2]);
    for (const Known& k : kKnown) {
        if (k.manufacturer == m && k.product == p) return k.size;
    }
    return 0;
}

bool SpiFram::transfer(bool write, const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len) {
    const uint32_t start = nowMs();
    for (;;) {
        const bool issued = write ? bus_.beginWrite(header, headerLen, data, len)
                                  : bus_.beginRead(header, headerLen, data, len);
        if (issued) break;
        ++polls_;
        if (nowMs() - start >= cfg_.busTimeoutMs) return fail(Error::Bus);
        yield();
    }
    while (bus_.isBusy()) {
        ++polls_;
        if (nowMs() - start >= cfg_.busTimeoutMs) return fail(Error::Bus);
        yield();
    }
    return bus_.lastOpFailed() ? fail(Error::Bus) : true;
}

bool SpiFram::readStatus(uint8_t& sr) {
    const uint8_t op = kReadStatus;
    return transfer(false, &op, 1, &sr, 1);
}

// WREN, checked: WEL must be set before a write (no chip, a wrong bus, or
// a part that won't take writes shows here).
bool SpiFram::writeEnable() {
    const uint8_t op = kWriteEnable;
    uint8_t sr = 0;
    if (!transfer(true, &op, 1, nullptr, 0) || !readStatus(sr)) return false;
    return (sr & kStatusWel) && sr != 0xFF ? true : fail(Error::WriteProtected);
}

uint8_t SpiFram::header(uint8_t op, uint32_t addr, uint8_t* h) const {
    h[0] = op;
    if (addrBytes_ == 3) {
        h[1] = static_cast<uint8_t>(addr >> 16);
        h[2] = static_cast<uint8_t>(addr >> 8);
        h[3] = static_cast<uint8_t>(addr);
        return 4;
    }
    h[1] = static_cast<uint8_t>(addr >> 8);
    h[2] = static_cast<uint8_t>(addr);
    return 3;
}

bool SpiFram::begin() {
    size_ = 0;
    error_ = Error::None;
    const uint8_t op = kReadId;
    for (auto& b : id_) b = 0;
    if (!transfer(false, &op, 1, id_, sizeof id_)) return false;
    bool allFF = true, all00 = true;
    for (uint8_t b : id_) {
        allFF = allFF && b == 0xFF;
        all00 = all00 && b == 0x00;
    }
    uint32_t size = cfg_.sizeBytes;
    if (size == 0) {
        if (allFF || all00) return fail(Error::NoChip);
        size = sizeFromId(id_);
        if (size == 0) return fail(Error::UnknownChip);
    }
    addrBytes_ = size > 65536 ? 3 : 2;

    uint8_t sr = 0;
    if (!readStatus(sr)) return false;
    if (sr & kStatusProtect) {
        const uint8_t cmd[2] = {kWriteStatus, 0x00};
        if (!writeEnable() || !transfer(true, cmd, 2, nullptr, 0) || !readStatus(sr)) return false;
        if (sr & kStatusProtect) return fail(Error::WriteProtected);
    }
    size_ = size;
    return true;
}

bool SpiFram::read(uint32_t addr, void* buf, size_t len) {
    if (!inRange(addr, len) || (buf == nullptr && len != 0)) return fail(Error::Range);
    uint8_t* p = static_cast<uint8_t*>(buf);
    while (len > 0) {
        const size_t n = len < iBlockTransport::kMaxDataLen ? len : iBlockTransport::kMaxDataLen;
        uint8_t h[4];
        if (!transfer(false, h, header(kRead, addr, h), p, n)) return false;
        addr += static_cast<uint32_t>(n);
        p += n;
        len -= n;
    }
    return true;
}

bool SpiFram::write(uint32_t addr, const void* data, size_t len) {
    if (!inRange(addr, len) || (data == nullptr && len != 0)) return fail(Error::Range);
    const uint8_t* p = static_cast<const uint8_t*>(data);
    while (len > 0) {
        const size_t n = len < iBlockTransport::kMaxDataLen ? len : iBlockTransport::kMaxDataLen;
        uint8_t h[4];
        if (!writeEnable()) return false;
        if (!transfer(true, h, header(kWrite, addr, h), const_cast<uint8_t*>(p), n)) return false;
        addr += static_cast<uint32_t>(n);
        p += n;
        len -= n;
    }
    return true;
}
