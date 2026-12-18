#include "I2cBlockTransport.h"

I2cBlockTransport::I2cBlockTransport(void* busHandle, uint8_t deviceAddr7bit, void* busMutex)
    : BusTransport(busHandle, busMutex), devAddr8bit_(static_cast<uint8_t>(deviceAddr7bit << 1)) {}

bool I2cBlockTransport::beginWrite(const uint8_t* header, uint8_t headerLen,
                                   const uint8_t* data, size_t len) {
    if (headerLen > kMaxIndexLen || len > kMaxDataLen) return false;
    if (headerLen == 0 && len == 0) return false;
    if ((headerLen != 0 && header == nullptr) || (len != 0 && data == nullptr)) return false;
    if (!beginTransfer()) return false;

    inIndex_ = false;
    bool issued;
    if (headerLen == 0) {
        issued = halMasterTransmit(const_cast<uint8_t*>(data), static_cast<uint16_t>(len));
    } else if (len == 0) {
        for (uint8_t i = 0; i < headerLen; ++i) header_[i] = header[i];
        issued = halMasterTransmit(header_, headerLen);
    } else {
        const uint16_t index = headerLen == 2 ? static_cast<uint16_t>((header[0] << 8) | header[1]) : header[0];
        issued = halMemWrite(index, headerLen, const_cast<uint8_t*>(data), static_cast<uint16_t>(len));
    }
    return endIssue(issued);
}

bool I2cBlockTransport::beginRead(const uint8_t* header, uint8_t headerLen,
                                  uint8_t* data, size_t len) {
    if (headerLen > kMaxIndexLen || len > kMaxDataLen || len == 0) return false;
    if ((headerLen != 0 && header == nullptr) || data == nullptr) return false;
    if (!beginTransfer()) return false;

    // Only now, with nothing of ours in flight, are the members free.
    data_    = data;
    dataLen_ = static_cast<uint16_t>(len);
    bool issued;
    if (headerLen == 0) {
        inIndex_ = false;
        issued = halMasterReceive(data_, dataLen_);
    } else {
        for (uint8_t i = 0; i < headerLen; ++i) header_[i] = header[i];
        inIndex_ = true;
        issued = halMasterTransmit(header_, headerLen);
        if (!issued) inIndex_ = false;
    }
    return endIssue(issued);
}

// Interrupt context. inIndex_ is cleared before the read is started: a
// hal*() that completes synchronously calls back in here from inside
// itself, and that second call must finish the transfer.
bool I2cBlockTransport::ContinueTransfer(bool& failed) {
    if (!inIndex_) return false;
    inIndex_ = false;
    if (failed) return false;   // the index wasn't acknowledged: no read
    if (!halMasterReceive(data_, dataLen_)) {
        failed = true;
        return false;
    }
    return true;
}
