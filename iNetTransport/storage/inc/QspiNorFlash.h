#pragma once
#include <cstddef>
#include <cstdint>
#include "iNorFlash.h"
#include "iQspiBus.h"

// A NOR flash chip on a quad-SPI bus, as a block device for LittleFsNor:
// the B-L475E-IOT01A's Macronix MX25R6435F (8 MB) on the STM32L475's
// QUADSPI, and other Macronix parts with the same commands.
//
//     static Stm32QspiBus bus(&hqspi, Stm32QspiBus::Prescalers{2, 1});
//     QspiNorFlash::Config c;
//     c.yield = [](void*) { osDelay(1); };
//     c.now = [](void*) { return osKernelGetTickCount(); };
//     static QspiNorFlash flash(bus, c);
//     flash.begin();
//     static LittleFsNor fs(flash, fsConfig);
//
// Everything follows ST's BSP for the board (stm32l475e_iot01_qspi.c, the
// b-l475e-iot01a-bsp repository) and ST's mx25r6435f.h: the commands, the
// line modes, the dummy cycles, the status and configuration bits. The
// MX25R6435F's datasheet wasn't read here; what is taken from general
// knowledge of it is said so where it is used.
//
// begin():
//  - the slow clock; a NOP (CS# pulsed: what wakes an MX25R from deep
//    power-down, as ST's BSP does) and at least 1 ms;
//  - reset enable (66h), reset (99h), at least 1 ms, then the busy bit
//    polled (ST polls at once; a reset can take longer during a program or
//    an erase: general knowledge);
//  - JEDEC ID (9Fh): 0x00/0xFF is no chip (asked again once after another
//    wake); up to 16 MB (3-byte addresses);
//  - the status register (05h), and for an MX25R its two configuration
//    bytes (15h). Wanted: the block protection bits (BP0..BP3) clear, QE
//    set for a Macronix part (quad), and the MX25R's L/H switch (CR2 bit
//    1) set for high performance. Written (06h, 01h: SR, CR1, CR2 for an
//    MX25R, SR alone otherwise) only when different, since they are
//    non-volatile, then read back: still different is WriteProtected;
//  - then the fast clock when high performance is on.
// A part from another maker is read and programmed on one line (0Bh, 8
// dummy cycles; 02h): its quad enable bit is elsewhere.
//
// read(): 4READ (EBh), 1-4-4, alternate byte 0xAA (no performance
// enhance), 4 dummy cycles: ST's. program(): 4PP (38h), 1-4-4, split at
// 256 byte pages, each after a checked write enable. erase(): 20h (4 KB).
// After a program or an erase the controller polls the busy bit (the CPU
// yields meanwhile), then the security register (2Bh) is read: P_FAIL or
// E_FAIL fail it (ProgramFailed, EraseFailed).
//
// powerDown(): B9h once the chip isn't busy; the next access sends a NOP
// and waits at least 1 ms first (ST: 30 us asleep before leaving, 35 us
// to leave).
//
// Every wait has a timeout: busTimeoutMs for each transfer, the program,
// erase, status-write and reset timeouts for the busy bit. A poll that
// times out is aborted.
class QspiNorFlash : public iNorFlash {
public:
    static constexpr uint32_t kPageBytes = 256;

    typedef void (*YieldFn)(void* ctx);
    typedef uint32_t (*ClockFn)(void* ctx);

    struct Config {
        YieldFn  yield = nullptr;            // between looks at the bus; nullptr: spin
        void*    yieldCtx = nullptr;
        ClockFn  now = nullptr;              // ms; nullptr: timeouts count looks instead
        void*    nowCtx = nullptr;
        bool     quad = true;                // four lines when the chip allows (Macronix)
        bool     highPerformance = true;     // MX25R: the L/H switch and the fast clock
        uint32_t eraseTimeoutMs = 400;       // a 4 KB sector: 240 ms at most (ST's mx25r6435f.h)
        uint32_t programTimeoutMs = 50;      // a page: ~10 ms at most (general knowledge)
        uint32_t statusTimeoutMs = 100;      // a status register write: ~30 ms (general knowledge)
        uint32_t resetTimeoutMs = 100;
        uint32_t busTimeoutMs = 200;         // one transfer
        uint16_t pollInterval = 0x10;        // bus clocks between status reads (ST's)
    };

    enum class Error : uint8_t {
        None, NoChip, Bus, WriteProtected, Timeout, Range, ProgramFailed, EraseFailed, TooBig
    };

    QspiNorFlash(iQspiBus& bus, const Config& cfg) : bus_(bus), cfg_(cfg) {}

    bool begin();

    uint32_t size() const override { return size_; }
    uint32_t jedecId() const { return jedec_; }
    Error    error() const { return error_; }
    bool     quadMode() const { return quad_; }
    bool     highPerformance() const { return hp_; }
    bool     asleep() const { return asleep_; }
    // How many times begin() found the status or configuration registers
    // not as wanted and wrote them.
    uint32_t statusWrites() const { return statusWrites_; }

    bool read(uint32_t addr, void* buf, size_t len) override;
    bool program(uint32_t addr, const void* data, size_t len) override;
    bool erase(uint32_t addr) override;
    bool powerDown() override;

private:
    enum class Op : uint8_t { Command, Read, Write, Poll };
    bool     run(Op op, const QspiCommand& c, uint8_t* buf, size_t len, uint8_t mask = 0, uint8_t match = 0,
                 uint32_t timeoutMs = 0);
    bool     simple(uint8_t instruction);
    bool     readReg(uint8_t instruction, uint8_t* buf, size_t len);
    bool     waitReady(uint32_t timeoutMs);
    bool     writeEnable();
    bool     checkFail(uint8_t bit, Error e);
    bool     wake();
    void     pause();
    bool     readId(uint8_t id[3]);
    bool     configure();
    uint32_t nowMs() const { return cfg_.now ? cfg_.now(cfg_.nowCtx) : looks_; }
    void     yield() const { if (cfg_.yield) cfg_.yield(cfg_.yieldCtx); }
    bool     fail(Error e) { error_ = e; return false; }

    iQspiBus& bus_;
    Config    cfg_;
    uint32_t  size_ = 0;
    uint32_t  jedec_ = 0;
    bool      macronix_ = false;
    bool      mx25r_ = false;
    bool      quad_ = false;
    bool      hp_ = false;
    bool      asleep_ = false;
    uint32_t  statusWrites_ = 0;
    uint32_t  looks_ = 0;
    Error     error_ = Error::None;
};
