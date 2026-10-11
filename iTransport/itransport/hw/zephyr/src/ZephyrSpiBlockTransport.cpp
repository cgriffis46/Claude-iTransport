#include "ZephyrSpiBlockTransport.h"
#include <string.h>

ZephyrSpiBlockTransport::ZephyrSpiBlockTransport(const struct spi_dt_spec* spec, struct k_sem* busLock,
                                                 void (*onDone)(void*), void* ctx)
    : spec_(spec), busLock_(busLock), onDone_(onDone), onDoneCtx_(ctx) {
    memset(txBufs_, 0, sizeof txBufs_);
    memset(rxBufs_, 0, sizeof rxBufs_);
    txSet_.buffers = txBufs_;
    txSet_.count = 0;
    rxSet_.buffers = rxBufs_;
    rxSet_.count = 0;
}

bool ZephyrSpiBlockTransport::beginWrite(const uint8_t* header, uint8_t headerLen,
                                         const uint8_t* data, size_t len) {
    return start(header, headerLen, data, nullptr, len);
}

bool ZephyrSpiBlockTransport::beginRead(const uint8_t* header, uint8_t headerLen,
                                        uint8_t* data, size_t len) {
    return start(header, headerLen, nullptr, data, len);
}

bool ZephyrSpiBlockTransport::start(const uint8_t* header, uint8_t headerLen,
                                    const uint8_t* txData, uint8_t* rxData, size_t len) {
    if (busy_ || spec_ == nullptr) return false;
    if (headerLen > kMaxHeaderLen || len > kMaxDataLen || (headerLen == 0 && len == 0)) return false;
    if ((headerLen != 0 && header == nullptr) || (len != 0 && txData == nullptr && rxData == nullptr)) return false;
    if (busLock_ != nullptr && k_sem_take(busLock_, K_NO_WAIT) != 0) {
        ++refused_;
        return false;
    }

    memcpy(header_, header, headerLen);
    // TX: the header, then the data (or, reading, nothing: the overrun
    // character goes out). RX: the header's bytes thrown away (a NULL
    // buffer), then the data. Zephyr skips zero-length buffers.
    size_t n = 0;
    if (headerLen) { txBufs_[n].buf = header_; txBufs_[n].len = headerLen; ++n; }
    if (len && txData) { txBufs_[n].buf = const_cast<uint8_t*>(txData); txBufs_[n].len = len; ++n; }
    txSet_.count = n;
    n = 0;
    if (rxData) {
        if (headerLen) { rxBufs_[n].buf = nullptr; rxBufs_[n].len = headerLen; ++n; }
        rxBufs_[n].buf = rxData; rxBufs_[n].len = len; ++n;
    }
    rxSet_.count = n;

    failed_ = false;
    busy_ = true;
    const int rc = spi_transceive_cb(spec_->bus, &spec_->config, &txSet_, rxSet_.count ? &rxSet_ : nullptr,
                                     &ZephyrSpiBlockTransport::done, this);
    if (rc != 0) {
        busy_ = false;
        ++refused_;
        if (busLock_ != nullptr) k_sem_give(busLock_);
        return false;
    }
    return true;
}

// The SPI interrupt (Zephyr's spi_context_complete()).
void ZephyrSpiBlockTransport::done(const struct device* dev, int result, void* self) {
    (void)dev;
    ZephyrSpiBlockTransport* t = static_cast<ZephyrSpiBlockTransport*>(self);
    if (result < 0) {
        t->failed_ = true;
        t->errors_ = t->errors_ + 1;
    }
    t->busy_ = false;
    if (t->busLock_ != nullptr) k_sem_give(t->busLock_);
    if (t->onDone_ != nullptr) t->onDone_(t->onDoneCtx_);
}
