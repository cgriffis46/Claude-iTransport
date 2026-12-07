#pragma once
#include <cstddef>
#include <cstdint>

// One command on a quad-SPI bus, phase by phase, as an STM32's QUADSPI (or
// an RP2040's PIO, or an ESP32's SPI in quad mode) sends it: an
// instruction, then optionally an address, alternate bytes, dummy cycles
// and data, each phase on 1, 2 or 4 lines (0: the phase is left out).
// Single data rate only.
struct QspiCommand {
    uint8_t  instruction = 0;
    uint8_t  instructionLines = 1;
    uint8_t  addressLines = 0;
    uint8_t  addressBytes = 3;     // 1..4, when addressLines isn't 0
    uint32_t address = 0;
    uint8_t  altLines = 0;
    uint8_t  altBytes = 1;         // 1..4, when altLines isn't 0
    uint32_t alt = 0;
    uint8_t  dummyCycles = 0;      // 0..31
    uint8_t  dataLines = 0;        // must be set for a read, a write or a poll
};

// A quad-SPI controller in its indirect mode, as QspiNorFlash needs it
// (the platform implements it: Stm32QspiBus on ST's HAL). Every begin*()
// only starts the operation, and is false when it couldn't be started (the
// bus busy, the command not one it can send); isBusy() is true until it
// has ended, after which lastOpFailed() says whether it went wrong. Buffers
// belong to the caller and must stay put until then. One user at a time.
class iQspiBus {
public:
    virtual ~iQspiBus() {}

    // A command without data (write enable, an erase, a reset).
    virtual bool beginCommand(const QspiCommand& cmd) = 0;
    // A command whose data phase reads len bytes (len >= 1).
    virtual bool beginRead(const QspiCommand& cmd, uint8_t* buf, size_t len) = 0;
    // A command whose data phase writes len bytes (len >= 1).
    virtual bool beginWrite(const QspiCommand& cmd, const uint8_t* data, size_t len) = 0;
    // The controller sends cmd (reading one byte) every intervalCycles bus
    // clocks until (byte & mask) == match, then the operation ends: the
    // chip's busy bit watched without the CPU. It never ends by itself
    // otherwise: the caller abort()s it after its timeout.
    virtual bool beginPoll(const QspiCommand& cmd, uint8_t mask, uint8_t match, uint16_t intervalCycles) = 0;

    virtual bool isBusy() const = 0;
    virtual bool lastOpFailed() const = 0;
    // Ends whatever is under way (lastOpFailed() then true). Short: it may
    // wait for the controller to stop, never for the chip.
    virtual void abort() = 0;

    // The clock for a chip that has been switched to a faster mode (the
    // MX25R's high-performance mode), or back. Not every platform has two.
    virtual void setFastClock(bool fast) { (void)fast; }
};
