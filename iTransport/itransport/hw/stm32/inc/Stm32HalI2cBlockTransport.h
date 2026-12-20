#pragma once
// The project's own main.h, not a specific family's _hal.h — see
// Stm32HalI2CTransport.h.
#include "main.h"
#include "I2cBlockTransport.h"
#include "FreeRtosTransport.h"

// The literal STM32 HAL calls behind I2cBlockTransport, the class you
// construct for a chip with a 16-bit index and blocks (VL53L7CX, ...):
//
//   Stm32HalI2cBlockTransport i2c(&hi2c1, 0x29, i2c1Mutex);
//
// Interrupt-driven (_IT) calls only: HAL_I2C_Mem_Write_IT with a 16- or
// 8-bit memory address for a write, HAL_I2C_Master_Transmit_IT (the
// index) then HAL_I2C_Master_Receive_IT for a read, the second started
// from the first's completion callback. They complete through
// Stm32I2CItCallbacks.cpp, the same callbacks as Stm32HalI2CTransport
// (both are BusTransports found by handle), so an I2CTransport for a
// sensor and an I2cBlockTransport can share a bus and its mutex.
//
// That a Receive_IT may be started from HAL_I2C_MasterTxCpltCallback
// (the HAL sets the handle READY before calling it) is general
// knowledge of ST's I2C HAL, not checked on a chip. The I2C event and
// error interrupts must be enabled in CubeMX.
class Stm32HalI2cBlockTransport : public FreeRtosTransport<I2cBlockTransport> {
public:
    Stm32HalI2cBlockTransport(I2C_HandleTypeDef* hi2c, uint8_t deviceAddr7bit, osMutexId_t busMutex)
        : FreeRtosTransport<I2cBlockTransport>(hi2c, deviceAddr7bit, busMutex) {}

protected:
    bool halMemWrite(uint16_t index, uint8_t indexLen, uint8_t* pData, uint16_t size) override;
    bool halMasterTransmit(uint8_t* pData, uint16_t size) override;
    bool halMasterReceive(uint8_t* pData, uint16_t size) override;

private:
    I2C_HandleTypeDef* hi2c() const { return static_cast<I2C_HandleTypeDef*>(busHandle_); }
};
