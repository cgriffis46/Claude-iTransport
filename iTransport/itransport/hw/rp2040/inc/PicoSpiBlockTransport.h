#pragma once
#include <cstdint>
#include "hardware/spi.h"
#include "pico/mutex.h"
#include "SpiBlockTransport.h"
#include "PicoSyncTransport.h"
#include "PicoSpiDma.h"

// iBlockTransport on the RP2040 / RP2350's SPI, through the Pico SDK,
// without blocking: a header then a block of data under one
// chip-select, as an SX126x radio or a W5500 wants.
//
//   spi_init(spi1, 8 * 1000 * 1000);                // mode, pins, as usual
//   gpio_set_function(10, GPIO_FUNC_SPI);           // SCK, MOSI, MISO
//   ...
//   sx126x<PicoSpiBlockTransport> radio(param, spi1, 13);   // chip-select on GPIO 13
//
// SpiBlockTransport does the sequencing: chip-select low, the header,
// and from the header's completion interrupt the data, straight from
// or into the caller's buffer; chip-select goes high once isBusy() sees
// it land. Each part is one DMA transfer on PicoSpiDma's two channels,
// shared with PicoSPITransport (one interrupt handler per DMA line for
// both). While reading, 0x00 goes out.
//
// Chip-select is a plain GPIO, driven here; the constructor makes it an
// output, high. busMutex and dmaIrq as PicoSPITransport's. A part is at
// most 65535 bytes (one DMA count, SpiBlockTransport's limit).
//
// Tested over the simulated RP2040 / RP2350 (test/rp2040/sim/), and with
// the SX1262 driver against a simulated SX1262 in iRadio; compiled with
// the Pico SDK for the RP2040. Not run on hardware.
class PicoSpiBlockTransport : public PicoSyncTransport<SpiBlockTransport> {
public:
    PicoSpiBlockTransport(spi_inst_t* spi, unsigned csPin, mutex_t* busMutex = nullptr, unsigned dmaIrq = 0);
    ~PicoSpiBlockTransport() override = default;

protected:
    bool halTransmit(uint8_t* tx, uint16_t len) override;
    bool halReceive(uint8_t* rx, uint16_t len) override;
    void halCsLow() override;
    void halCsHigh() override;

private:
    PicoSpiDma dma_;
};
