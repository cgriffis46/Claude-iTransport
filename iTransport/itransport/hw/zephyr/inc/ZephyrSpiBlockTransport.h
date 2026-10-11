#pragma once
#include <cstddef>
#include <cstdint>
#include <zephyr/kernel.h>
#include <zephyr/drivers/spi.h>
#include "iBlockTransport.h"

// iBlockTransport on Zephyr's SPI API, without blocking (needs
// CONFIG_SPI_ASYNC). Used by the SX126x radio driver:
//
//   static const struct spi_dt_spec loraSpi =
//       SPI_DT_SPEC_GET(DT_NODELABEL(lora), SPI_WORD_SET(8) | SPI_TRANSFER_MSB);
//   static K_SEM_DEFINE(spi1Lock, 1, 1);     // one per SPI bus, or none
//   sx126x<ZephyrSpiBlockTransport> radio(param, &loraSpi, &spi1Lock, onSpiDone, nullptr);
//
// A transfer is one spi_transceive_cb() call: the header and the data as
// a two-buffer set, so chip-select (the devicetree's cs-gpios, driven by
// Zephyr) stays low across both. The bytes clocked out while reading are
// the controller's overrun character (devicetree `overrun-character`,
// 0xFF by default on the nRF; the SX126x ignores them, and 0x00 is its
// NOP). Zephyr calls back from the SPI interrupt when it is done; that
// clears isBusy() and calls the onDone hook, which a thread that sleeps
// on its transfers uses to wake (xMeshNode::wakeFromIsr(),
// xsx126x::wakeFromIsr(void*)). A driver inherits its transport, so the
// hook is given to the constructor, through the driver's.
//
// The header is copied (as iBlockTransport promises); the data is not,
// and must stay put until isBusy() is false. On an nRF the SPIM's DMA
// reads only RAM: data written from flash (a const table) fails unless
// CONFIG_SPI_NRFX_RAM_BUFFER_SIZE gives the driver a bounce buffer.
//
// Bus sharing: Zephyr's SPI driver locks the bus for the length of a
// transfer, and a second caller would wait for it (K_FOREVER) inside
// spi_transceive_cb(). To keep "false when the bus is in use" instead,
// give every transport on the bus the same k_sem (initial 1, limit 1):
// it is taken without waiting before a transfer and given back in the
// completion interrupt. Without one, the transport assumes it has the
// bus to itself.
//
// Checked by compiling against Zephyr v4.4.2 for the RAK4631
// (rak4631/nrf52840); not run on hardware.
class ZephyrSpiBlockTransport : public iBlockTransport {
public:
    // spec and busLock must outlive the transport. onDone(ctx) is called
    // from the SPI interrupt when a transfer finishes, after isBusy() has
    // gone false.
    explicit ZephyrSpiBlockTransport(const struct spi_dt_spec* spec, struct k_sem* busLock = nullptr,
                                     void (*onDone)(void* ctx) = nullptr, void* ctx = nullptr);
    ~ZephyrSpiBlockTransport() override = default;

    bool beginWrite(const uint8_t* header, uint8_t headerLen, const uint8_t* data, size_t len) override;
    bool beginRead(const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len) override;
    bool isBusy() const override { return busy_; }
    bool lastOpFailed() const override { return failed_; }

    // Transfers that could not start (bus in use, or refused by Zephyr),
    // and those that finished with an error.
    uint32_t refused() const { return refused_; }
    uint32_t errors() const { return errors_; }

private:
    bool start(const uint8_t* header, uint8_t headerLen, const uint8_t* txData, uint8_t* rxData, size_t len);
    static void done(const struct device* dev, int result, void* self);

    const struct spi_dt_spec* spec_;
    struct k_sem* busLock_;
    uint8_t header_[kMaxHeaderLen] = {0};
    struct spi_buf txBufs_[2];
    struct spi_buf rxBufs_[2];
    struct spi_buf_set txSet_;
    struct spi_buf_set rxSet_;
    volatile bool busy_ = false;
    volatile bool failed_ = false;
    void (*onDone_)(void*) = nullptr;
    void* onDoneCtx_ = nullptr;
    uint32_t refused_ = 0;
    volatile uint32_t errors_ = 0;
};
