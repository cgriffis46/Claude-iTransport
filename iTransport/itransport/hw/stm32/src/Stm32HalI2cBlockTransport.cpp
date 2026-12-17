#include "Stm32HalI2cBlockTransport.h"

bool Stm32HalI2cBlockTransport::halMemWrite(uint16_t index, uint8_t indexLen, uint8_t* pData, uint16_t size) {
    return HAL_I2C_Mem_Write_IT(hi2c(), devAddr8bit_, index,
                                indexLen == 2 ? I2C_MEMADD_SIZE_16BIT : I2C_MEMADD_SIZE_8BIT,
                                pData, size) == HAL_OK;
}

bool Stm32HalI2cBlockTransport::halMasterTransmit(uint8_t* pData, uint16_t size) {
    return HAL_I2C_Master_Transmit_IT(hi2c(), devAddr8bit_, pData, size) == HAL_OK;
}

bool Stm32HalI2cBlockTransport::halMasterReceive(uint8_t* pData, uint16_t size) {
    return HAL_I2C_Master_Receive_IT(hi2c(), devAddr8bit_, pData, size) == HAL_OK;
}
