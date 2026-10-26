#pragma once
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "I2CTransport.h"
#include "EspIdfBusTransport.h"
#include "EspIdfI2CBus.h"

// ISensorTransport for one device on an ESP32 I2C controller
// (EspIdfI2CBus), so every isensor driver runs on an ESP32:
//
//   static EspIdfI2CBus i2c0(busConfig);
//   static bme280<EspIdfI2CTransport> env(param, i2c0, BME280_ADDR);
//   i2c0.begin();
//   env.begin();               // EspIdfI2CTransport::begin(): adds the device
//
// Each transfer is a request handed to the bus's worker task; the
// calling task returns at once and, inside isBusy(), sleeps on its
// notification slot 1 until the worker reports it (EspIdfBusTransport).
// NACKs and timeouts come back as failed transfers.
//
// checkDevice() probes the address with i2c_master_probe(), which blocks
// the caller for up to the bus's xferTimeoutMs per try, as
// HAL_I2C_IsDeviceReady() does on the STM32 (see I2CTransport).
class EspIdfI2CTransport : public EspIdfBusTransport<I2CTransport> {
public:
    EspIdfI2CTransport(EspIdfI2CBus& bus, uint8_t deviceAddr7bit, uint32_t sclHz = 100000);
    ~EspIdfI2CTransport() override;

    // Adds the device to the bus (after EspIdfI2CBus::begin()). ESP_OK,
    // or the driver's error. Until then every transfer is refused.
    esp_err_t begin();

    uint8_t address() const { return addr7_; }

protected:
    bool halMemWrite(uint8_t reg, uint8_t* pData, uint16_t size) override;
    bool halMemRead(uint8_t reg, uint8_t* pData, uint16_t size) override;
    bool halMasterTransmit(uint8_t* pData, uint16_t size) override;
    bool halMasterReceive(uint8_t* pData, uint16_t size) override;
    bool halIsDeviceReady(uint32_t trials, uint32_t timeout) override;

private:
    bool submit(EspIdfI2CBus::Op op, const uint8_t* tx, size_t txLen, uint8_t* rx, size_t rxLen);

    EspIdfI2CBus&           bus_;
    i2c_master_dev_handle_t dev_ = nullptr;
    uint8_t                 addr7_;
    uint32_t                sclHz_;
    uint8_t                 reg_ = 0;                          // a register read's address byte
    uint8_t                 tx_[1 + kMaxWriteLen] = {0};       // a register write: address, then data
};
