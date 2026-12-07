#pragma once
#include <cstddef>
#include <cstdint>
#include "iBlockTransport.h"
#include "iNorFlash.h"

// A serial NOR flash chip on SPI (Winbond W25Q, Macronix MX25L, GigaDevice
// GD25Q, ISSI IS25LP, Microchip SST26, and others that follow the common
// command set), as a block device for a file system (LittleFsNor):
//
//     static Stm32HalSpiBlockTransport bus(&hspi2, FLASH_CS_GPIO_Port, FLASH_CS_Pin, spi2Mutex);
//     SpiNorFlash::Config c;
//     c.yield = [](void*) { vTaskDelay(1); };              // while the chip works
//     c.now = [](void*) { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); };
//     static SpiNorFlash flash(bus, c);
//     flash.begin();                                       // finds the size from the JEDEC ID
//
// Unlike the drivers that run as state machines, every call here waits
// until it is done: a file system calls its block device that way. It
// waits by calling Config::yield between looks at the bus and at the
// chip's busy bit, so other threads run meanwhile. Call it from one
// thread at a time (LittleFsNor's lock sees to that).
//
// begin() wakes the chip from deep power-down, reads the JEDEC ID, takes
// the size from its capacity byte (2^n bytes), uses 4-byte addresses
// above 16 MB, and clears the block-protection bits some chips power up
// with (SST26: a global unlock). Programs are split at 256-byte page
// boundaries. Each program or erase is preceded by a write enable that
// is checked (a WP pin held low shows here), and followed by a wait on
// the busy bit, with a timeout.
//
// powerDown() sends the chip to deep power-down (B9h) once it isn't busy:
// a W25Q32RV draws 0.1 uA there against 10 uA (28 max) in standby, which
// matters on a battery (Winbond's W25Q32RV Rev E and W25Q32JV Rev I
// datasheets). The next read, program or erase wakes it first (ABh), so a
// file system on top needn't know. A chip asleep or just woken answers
// nothing until tRES1 (3 us) has passed, and one just powered until tVSL
// (20 us): the wake waits at least 1 ms by Config::now (20 yields without
// it), and begin() reads the JEDEC ID a second time, after another wake,
// if the first read finds no chip.
class SpiNorFlash : public iNorFlash {
public:
    static constexpr uint32_t kPageBytes = 256;

    typedef void (*YieldFn)(void* ctx);
    typedef uint32_t (*ClockFn)(void* ctx);

    struct Config {
        YieldFn  yield = nullptr;         // between polls; nullptr: spin
        void*    yieldCtx = nullptr;
        ClockFn  now = nullptr;           // ms; nullptr: timeouts count polls instead
        void*    nowCtx = nullptr;
        uint32_t eraseTimeoutMs = 2000;   // a 4 KB sector: typically 45 ms, up to 400 ms
        uint32_t programTimeoutMs = 50;   // a page: typically 0.7 ms, up to 3 ms
        uint32_t busTimeoutMs = 200;      // to get the SPI bus, and for a transfer
    };

    enum class Error : uint8_t { None, NoChip, Bus, WriteProtected, Timeout, Range };

    explicit SpiNorFlash(iBlockTransport& bus) : SpiNorFlash(bus, Config()) {}
    SpiNorFlash(iBlockTransport& bus, const Config& cfg) : bus_(bus), cfg_(cfg) {}

    bool begin();

    uint32_t size() const override { return size_; }   // bytes; 0 before begin()
    uint32_t jedecId() const { return jedec_; }    // manufacturer, type, capacity
    Error    error() const { return error_; }

    bool read(uint32_t addr, void* buf, size_t len) override;
    bool program(uint32_t addr, const void* data, size_t len) override;   // only clears bits: erase first
    bool erase(uint32_t addr) override;                                   // the 4 KB sector holding addr

    bool powerDown() override;                     // deep power-down, after any program or erase
    bool asleep() const { return asleep_; }

private:
    bool     transfer(bool write, const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len);
    bool     command(uint8_t op);
    bool     readStatus(uint8_t& sr);
    bool     writeEnable();
    bool     waitReady(uint32_t timeoutMs);
    bool     wake();
    void     waitWake();
    bool     readId(uint8_t id[3]);
    uint8_t  header(uint8_t op3, uint8_t op4, uint32_t addr, uint8_t* h) const;
    uint32_t nowMs() const;
    void     yield() const { if (cfg_.yield) cfg_.yield(cfg_.yieldCtx); }
    bool     fail(Error e) { error_ = e; return false; }

    iBlockTransport& bus_;
    Config           cfg_;
    uint32_t         size_ = 0;
    uint32_t         jedec_ = 0;
    bool             fourByte_ = false;
    bool             asleep_ = false;
    Error            error_ = Error::None;
    uint32_t         polls_ = 0;    // the clock when Config::now is missing
};
