#include "PicoSpiDma.h"
#include "BusTransport.h"
#include "hardware/dma.h"
#include "hardware/irq.h"

namespace {

// Which SPI each DMA channel's completion belongs to, by the receive
// channel's number. 12 channels and 2 DMA interrupt lines on the
// RP2040, 16 and 4 on the RP2350.
constexpr unsigned kChannels = NUM_DMA_CHANNELS;
constexpr unsigned kDmaIrqs  = NUM_DMA_IRQS;
PicoSpiDma* s_byRxChannel[kChannels] = {};
spi_inst_t* s_spiByRxChannel[kChannels] = {};
unsigned    s_lineByRxChannel[kChannels] = {};
bool s_irqInstalled[kDmaIrqs] = {};

void dmaIrq0() { PicoSpiDma::handleDmaIrq(0); }
void dmaIrq1() { PicoSpiDma::handleDmaIrq(1); }
#if NUM_DMA_IRQS > 2
void dmaIrq2() { PicoSpiDma::handleDmaIrq(2); }
void dmaIrq3() { PicoSpiDma::handleDmaIrq(3); }
#endif

irq_handler_t dmaHandler(unsigned line) {
    switch (line) {
#if NUM_DMA_IRQS > 2
    case 2:  return dmaIrq2;
    case 3:  return dmaIrq3;
#endif
    case 1:  return dmaIrq1;
    default: return dmaIrq0;
    }
}

} // namespace

PicoSpiDma::PicoSpiDma(spi_inst_t* spi, unsigned dmaIrq)
    : spi_(spi), dmaIrq_(dmaIrq < kDmaIrqs ? dmaIrq : 0) {
    txChan_ = dma_claim_unused_channel(false);
    rxChan_ = dma_claim_unused_channel(false);
    if (txChan_ < 0 || rxChan_ < 0) {   // no channels left: every transfer will be refused
        if (txChan_ >= 0) dma_channel_unclaim(static_cast<unsigned>(txChan_));
        if (rxChan_ >= 0) dma_channel_unclaim(static_cast<unsigned>(rxChan_));
        txChan_ = rxChan_ = -1;
        return;
    }

    s_byRxChannel[rxChan_] = this;
    s_spiByRxChannel[rxChan_] = spi_;
    s_lineByRxChannel[rxChan_] = dmaIrq_;
    dma_irqn_set_channel_enabled(dmaIrq_, static_cast<unsigned>(rxChan_), true);
    if (!s_irqInstalled[dmaIrq_]) {
        const unsigned irq = DMA_IRQ_0 + dmaIrq_;
        irq_add_shared_handler(irq, dmaHandler(dmaIrq_), PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
        irq_set_enabled(irq, true);
        s_irqInstalled[dmaIrq_] = true;
    }
}

PicoSpiDma::~PicoSpiDma() {
    if (rxChan_ < 0) return;
    dma_irqn_set_channel_enabled(dmaIrq_, static_cast<unsigned>(rxChan_), false);
    dma_channel_abort(static_cast<unsigned>(txChan_));
    dma_channel_abort(static_cast<unsigned>(rxChan_));
    s_byRxChannel[rxChan_] = nullptr;
    s_spiByRxChannel[rxChan_] = nullptr;
    dma_channel_unclaim(static_cast<unsigned>(txChan_));
    dma_channel_unclaim(static_cast<unsigned>(rxChan_));
}

bool PicoSpiDma::start(const uint8_t* tx, uint8_t* rx, uint16_t len) {
    if (rxChan_ < 0 || len == 0) return false;
    spi_hw_t* hw = spi_get_hw(spi_);

    // Anything left in the receive FIFO would land at the front of
    // this transfer's bytes, and a stale overrun would stop it.
    while (hw->sr & SPI_SSPSR_RNE_BITS) {
        const uint32_t d = hw->dr;
        (void)d;
    }
    hw->icr = SPI_SSPICR_RORIC_BITS;

    dma_channel_config c = dma_channel_get_default_config(static_cast<unsigned>(rxChan_));
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, rx != nullptr);
    channel_config_set_dreq(&c, spi_get_dreq(spi_, false));
    dma_channel_configure(static_cast<unsigned>(rxChan_), &c,
                          rx != nullptr ? rx : &rxScratch_, &hw->dr, len, false);

    c = dma_channel_get_default_config(static_cast<unsigned>(txChan_));
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, tx != nullptr);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(spi_, true));
    dma_channel_configure(static_cast<unsigned>(txChan_), &c, &hw->dr,
                          tx != nullptr ? tx : &fill_, len, false);

    // Both at once, so the receive side is ready for the first byte.
    dma_start_channel_mask((1u << rxChan_) | (1u << txChan_));
    return true;
}

// Interrupt context. The status is acknowledged before the transport
// hears of it: it may start its next part on the same channel at once.
void PicoSpiDma::handleDmaIrq(unsigned dmaIrq) {
    for (unsigned ch = 0; ch < kChannels; ++ch) {
        if (s_byRxChannel[ch] == nullptr || s_lineByRxChannel[ch] != dmaIrq) continue;
        if (!dma_irqn_get_channel_status(dmaIrq, ch)) continue;
        dma_irqn_acknowledge_channel(dmaIrq, ch);
        BusTransport::onTransferComplete(s_spiByRxChannel[ch], false);
    }
}
