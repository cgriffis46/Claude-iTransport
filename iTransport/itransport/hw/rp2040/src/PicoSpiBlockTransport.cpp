#include "PicoSpiBlockTransport.h"
#include "hardware/gpio.h"

PicoSpiBlockTransport::PicoSpiBlockTransport(spi_inst_t* spi, unsigned csPin, mutex_t* busMutex, unsigned dmaIrq)
    : PicoSyncTransport<SpiBlockTransport>(spi, nullptr, static_cast<uint16_t>(csPin), busMutex),
      dma_(spi, dmaIrq) {
    gpio_init(csPin);
    gpio_put(csPin, true);
    gpio_set_dir(csPin, GPIO_OUT);
}

bool PicoSpiBlockTransport::halTransmit(uint8_t* tx, uint16_t len) {
    return dma_.start(tx, nullptr, len);
}

bool PicoSpiBlockTransport::halReceive(uint8_t* rx, uint16_t len) {
    return dma_.start(nullptr, rx, len);
}

void PicoSpiBlockTransport::halCsLow() {
    gpio_put(csPin_, false);
}

void PicoSpiBlockTransport::halCsHigh() {
    gpio_put(csPin_, true);
}
