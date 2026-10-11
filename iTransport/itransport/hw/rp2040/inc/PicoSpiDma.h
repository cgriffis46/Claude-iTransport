#pragma once
#include <cstdint>
#include "hardware/spi.h"

// One SPI transfer at a time on two DMA channels: what PicoSPITransport
// and PicoSpiBlockTransport share.
//
// The transmit channel feeds the SPI transmit FIFO, from the caller's
// buffer or, with no buffer, a fill byte (0x00) over and over; the
// receive channel empties the receive FIFO into the caller's buffer or,
// with none, a scratch byte. The transfer is over when the receive
// channel finishes, since by then every byte has been clocked both ways,
// and its interrupt calls BusTransport::onTransferComplete(spi, false):
// the transport waiting on that bus takes it from there (and may start
// the next part of its transfer from inside that call).
//
// The channels are claimed by the constructor (none left: ready() is
// false and every start() refused) and given back by the destructor.
// The DMA interrupt line (DMA_IRQ_0 by default; 1, or on the RP2350 up
// to 3) gets one shared handler, installed by the first user of it.
class PicoSpiDma {
public:
    PicoSpiDma(spi_inst_t* spi, unsigned dmaIrq);
    ~PicoSpiDma();
    PicoSpiDma(const PicoSpiDma&) = delete;
    PicoSpiDma& operator=(const PicoSpiDma&) = delete;

    bool ready() const { return rxChan_ >= 0; }

    // tx nullptr: the fill byte goes out. rx nullptr: what comes in is
    // thrown away. len > 0. Safe to call from the DMA interrupt.
    bool start(const uint8_t* tx, uint8_t* rx, uint16_t len);

    // The DMA interrupt for line `dmaIrq`. Installed by the constructor;
    // public for a test to call.
    static void handleDmaIrq(unsigned dmaIrq);

private:
    spi_inst_t* spi_;
    unsigned dmaIrq_;
    int      txChan_ = -1;
    int      rxChan_ = -1;
    uint8_t  rxScratch_ = 0;   // where unwanted received bytes go
    uint8_t  fill_ = 0x00;     // what goes out while reading (an SX126x's NOP)
};
