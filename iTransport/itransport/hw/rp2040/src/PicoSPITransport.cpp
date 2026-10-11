#include "PicoSPITransport.h"
#include "hardware/gpio.h"

PicoSPITransport::PicoSPITransport(spi_inst_t* spi, unsigned csPin, mutex_t* busMutex, unsigned dmaIrq)
    : PicoSyncTransport<SPITransport>(spi, nullptr, static_cast<uint16_t>(csPin), busMutex),
      dma_(spi, dmaIrq) {
    gpio_init(csPin);
    gpio_put(csPin, true);
    gpio_set_dir(csPin, GPIO_OUT);
}

void PicoSPITransport::handleDmaIrq(unsigned dmaIrq) {
    PicoSpiDma::handleDmaIrq(dmaIrq);
}

bool PicoSPITransport::halTransmit(uint8_t* txBuf, uint16_t len) {
    return dma_.start(txBuf, nullptr, len);
}

bool PicoSPITransport::halTransmitReceive(uint8_t* txBuf, uint8_t* rxBuf, uint16_t len) {
    return dma_.start(txBuf, rxBuf, len);
}

void PicoSPITransport::halCsLow() {
    gpio_put(csPin_, false);
}

void PicoSPITransport::halCsHigh() {
    gpio_put(csPin_, true);
}
