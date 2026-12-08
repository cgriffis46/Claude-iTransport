#pragma once
#include <cstddef>
#include <cstdint>
#include "iBlockTransport.h"
#include "iNvRam.h"

// An SPI FRAM (Fujitsu MB85RS, Infineon/Cypress FM25V, Lapis MR45V) as an
// iNvRam: read and written byte by byte, in place, at the bus's speed (no
// erase, no busy time), keeping its data without power, and rated for
// something like 10^12..10^14 writes a byte (general knowledge of the
// families' datasheets, not read here). What PLCTransport's retained tags
// live on when a flash chip's erase cycles are too few.
//
//     static Stm32HalSpiBlockTransport bus(&hspi1, FRAM_CS_GPIO_Port, FRAM_CS_Pin, spi1Mutex);
//     SpiFram::Config c;
//     c.yield = [](void*) { osDelay(1); };
//     c.now = [](void*) { return osKernelGetTickCount(); };
//     static SpiFram fram(bus, c);
//     fram.begin();                     // the size from the device ID
//
// Commands (SPI mode 0 or 3, MSB first): WREN 06h, RDSR 05h, WRSR 01h,
// READ 03h, WRITE 02h, RDID 9Fh, each followed by a 2-byte address up to
// 64 KB and a 3-byte one above. From Adafruit's Adafruit_FRAM_SPI (BSD),
// which also gives the device IDs and sizes below; Fujitsu's and
// Infineon's datasheets were not read here.
//
// begin(): RDID (9 bytes), the size from the table (or Config::sizeBytes
// for a part without RDID or not in the table), then the status register:
// block protection (BP1, BP0) and WPEN cleared if set (WREN, WRSR 00h,
// read back: WriteProtected if they stay, i.e. WP held low with WPEN).
//
// write(): WREN, then RDSR to see WEL set (a chip that never sets it isn't
// there, or the bus is wrong: Error::WriteProtected), then WRITE with the
// data in the same transfer (chip select low across both, as
// iBlockTransport does). The chip clears WEL itself when CS rises. A write
// longer than iBlockTransport::kMaxDataLen is sent in pieces.
//
// Like SpiNorFlash, every call waits for its transfer by polling the bus,
// calling Config::yield between looks, and gives up after busTimeoutMs.
class SpiFram : public iNvRam {
public:
    typedef void (*YieldFn)(void* ctx);
    typedef uint32_t (*ClockFn)(void* ctx);

    struct Config {
        YieldFn  yield = nullptr;       // between polls; nullptr: spin
        void*    yieldCtx = nullptr;
        ClockFn  now = nullptr;         // ms; nullptr: timeouts count polls instead
        void*    nowCtx = nullptr;
        uint32_t busTimeoutMs = 200;    // to get the bus, and for one transfer
        uint32_t sizeBytes = 0;         // 0: from the device ID
    };

    enum class Error : uint8_t {
        None,
        NoChip,           // RDID read all 0x00 or 0xFF
        UnknownChip,      // an ID not in the table, and no Config::sizeBytes
        Bus,              // the transport refused, failed or timed out
        WriteProtected,   // WEL never set, or BP/WPEN couldn't be cleared
        Range,            // past the end
    };

    explicit SpiFram(iBlockTransport& bus) : SpiFram(bus, Config()) {}
    SpiFram(iBlockTransport& bus, const Config& cfg) : bus_(bus), cfg_(cfg) {}

    bool begin();

    uint32_t size() const override { return size_; }
    bool read(uint32_t addr, void* buf, size_t len) override;
    bool write(uint32_t addr, const void* data, size_t len) override;

    Error error() const { return error_; }
    const uint8_t* id() const { return id_; }   // RDID's 9 bytes
    uint8_t addressBytes() const { return addrBytes_; }

    // A known part's size from its RDID bytes (9), or 0.
    static uint32_t sizeFromId(const uint8_t* id);

private:
    bool     transfer(bool write, const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len);
    bool     readStatus(uint8_t& sr);
    bool     writeEnable();
    uint8_t  header(uint8_t op, uint32_t addr, uint8_t* h) const;
    uint32_t nowMs() const { return cfg_.now ? cfg_.now(cfg_.nowCtx) : polls_; }
    void     yield() const { if (cfg_.yield) cfg_.yield(cfg_.yieldCtx); }
    bool     fail(Error e) { error_ = e; return false; }
    bool     inRange(uint32_t addr, size_t len) const { return size_ != 0 && len <= size_ && addr <= size_ - len; }

    iBlockTransport& bus_;
    Config           cfg_;
    uint32_t         size_ = 0;
    uint8_t          addrBytes_ = 2;
    uint8_t          id_[9] = {};
    Error            error_ = Error::None;
    uint32_t         polls_ = 0;
};
