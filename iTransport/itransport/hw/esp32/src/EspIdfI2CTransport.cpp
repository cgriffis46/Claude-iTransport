#include "EspIdfI2CTransport.h"
#include <cstring>

EspIdfI2CTransport::EspIdfI2CTransport(EspIdfI2CBus& bus, uint8_t deviceAddr7bit, uint32_t sclHz)
    : EspIdfBusTransport<I2CTransport>(&bus, deviceAddr7bit, bus.mutex()),
      bus_(bus), addr7_(deviceAddr7bit), sclHz_(sclHz) {}

EspIdfI2CTransport::~EspIdfI2CTransport() {
    if (dev_ != nullptr) i2c_master_bus_rm_device(dev_);
}

esp_err_t EspIdfI2CTransport::begin() {
    if (dev_ != nullptr) return ESP_ERR_INVALID_STATE;
    if (bus_.handle() == nullptr) return ESP_ERR_INVALID_STATE;
    i2c_device_config_t dc;
    std::memset(&dc, 0, sizeof dc);
    dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dc.device_address = addr7_;
    dc.scl_speed_hz = sclHz_;
    dc.scl_wait_us = 0;               // the controller's default clock-stretch limit
    esp_err_t err = i2c_master_bus_add_device(bus_.handle(), &dc, &dev_);
    if (err != ESP_OK) dev_ = nullptr;
    return err;
}

bool EspIdfI2CTransport::submit(EspIdfI2CBus::Op op, const uint8_t* tx, size_t txLen,
                                uint8_t* rx, size_t rxLen) {
    if (dev_ == nullptr) return false;
    EspIdfI2CBus::Request r;
    r.dev = dev_;
    r.op = op;
    r.tx = tx;
    r.txLen = txLen;
    r.rx = rx;
    r.rxLen = rxLen;
    return bus_.submit(r);
}

bool EspIdfI2CTransport::halMemWrite(uint8_t reg, uint8_t* pData, uint16_t size) {
    if (size > kMaxWriteLen) return false;
    tx_[0] = reg;
    std::memcpy(tx_ + 1, pData, size);
    return submit(EspIdfI2CBus::Op::Write, tx_, size + 1u, nullptr, 0);
}

bool EspIdfI2CTransport::halMemRead(uint8_t reg, uint8_t* pData, uint16_t size) {
    reg_ = reg;
    return submit(EspIdfI2CBus::Op::WriteRead, &reg_, 1, pData, size);
}

bool EspIdfI2CTransport::halMasterTransmit(uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::Write, pData, size, nullptr, 0);
}

bool EspIdfI2CTransport::halMasterReceive(uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::Read, nullptr, 0, pData, size);
}

// Called by I2CTransport::checkDevice() with the bus mutex held, so the
// worker is idle. `timeout` (HAL ms) is replaced by the bus's own
// transfer timeout.
bool EspIdfI2CTransport::halIsDeviceReady(uint32_t trials, uint32_t timeout) {
    (void)timeout;
    if (bus_.handle() == nullptr) return false;
    for (uint32_t i = 0; i < trials; ++i) {
        if (i2c_master_probe(bus_.handle(), addr7_, bus_.config().xferTimeoutMs) == ESP_OK) return true;
    }
    return false;
}
