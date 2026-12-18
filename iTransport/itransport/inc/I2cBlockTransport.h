#pragma once
#include "iBlockTransport.h"
#include "BusTransport.h"

// iBlockTransport over I2C, for chips that take a 16-bit (or 8-bit)
// register index and then a block of any length with auto-increment:
// the VL53L5CX/L7CX/L8CX multizone time-of-flight sensors, I2C FRAM
// and EEPROM, ...
//
// The header is the index, sent most significant byte first. It is
// what ISensorTransport can't carry: its register is one byte and a
// write at most kMaxWriteLen bytes, copied. Here the data goes straight
// from the caller's buffer (a firmware image in flash) and into it.
//
//   write, header 1..2 bytes:  START addr+W index data... STOP
//                              (one hardware call: halMemWrite())
//   read,  header 1..2 bytes:  START addr+W index STOP,
//                              START addr+R data... STOP
//                              (two calls, the second started from the
//                              first's interrupt, as SpiBlockTransport's
//                              data phase is)
//   header 0:                  the data alone, either way
//   write with no data:        the header alone (sets the index)
//
// A read sends a STOP between the index and the data, as ST's VL53L7CX
// datasheet draws it (DS13865 Rev 8, figures 13 and 15), rather than a
// repeated start. The bus is held (BusTransport's mutex) across both
// parts, so no other transport on the bus gets in between.
//
// A header longer than 2 bytes is refused: the HAL's memory-address
// calls take one or two.
//
// The hal*() calls are left for a further-derived class:
// Stm32HalI2cBlockTransport on STM32. Each must end in
// onTransferComplete(), from the bus interrupt or directly.
class I2cBlockTransport : public iBlockTransport, public BusTransport {
public:
    I2cBlockTransport(void* busHandle, uint8_t deviceAddr7bit, void* busMutex);
    ~I2cBlockTransport() override = default;

    static constexpr uint8_t kMaxIndexLen = 2;

    bool beginWrite(const uint8_t* header, uint8_t headerLen,
                    const uint8_t* data, size_t len) override;
    bool beginRead(const uint8_t* header, uint8_t headerLen,
                   uint8_t* data, size_t len) override;
    bool isBusy() const override { return BusTransport::isBusy(); }
    bool lastOpFailed() const override { return BusTransport::lastOpFailed(); }

protected:
    // START, address+W, the index (indexLen bytes, MSB first), pData,
    // STOP. pData is never written to (non-const for older HALs).
    virtual bool halMemWrite(uint16_t index, uint8_t indexLen, uint8_t* pData, uint16_t size) = 0;
    // START, address+W or +R, the bytes, STOP.
    virtual bool halMasterTransmit(uint8_t* pData, uint16_t size) = 0;
    virtual bool halMasterReceive(uint8_t* pData, uint16_t size) = 0;

    // Interrupt context: the index has gone out; start the read.
    bool ContinueTransfer(bool& failed) override;

    uint8_t devAddr8bit_; // 7-bit address pre-shifted for HAL's 8-bit convention

private:
    uint8_t       header_[kMaxIndexLen] = {0};
    uint8_t*      data_    = nullptr;
    uint16_t      dataLen_ = 0;
    volatile bool inIndex_ = false; // a read's index phase in flight; the data is still to come
};
