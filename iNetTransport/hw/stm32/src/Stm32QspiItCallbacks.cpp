/*
 * Stm32QspiItCallbacks.cpp
 *
 *  The HAL's weak QSPI callbacks, overridden for Stm32QspiBus. Compile this
 *  file into the application (from a static library the linker keeps the
 *  HAL's weak versions), with USE_HAL_QSPI_REGISTER_CALLBACKS 0.
 */
#include "Stm32QspiBus.h"

extern "C" {

void HAL_QSPI_CmdCpltCallback(QSPI_HandleTypeDef* h) { Stm32QspiBus::onDone(h, false); }
void HAL_QSPI_RxCpltCallback(QSPI_HandleTypeDef* h) { Stm32QspiBus::onDone(h, false); }
void HAL_QSPI_TxCpltCallback(QSPI_HandleTypeDef* h) { Stm32QspiBus::onDone(h, false); }
void HAL_QSPI_StatusMatchCallback(QSPI_HandleTypeDef* h) { Stm32QspiBus::onDone(h, false); }
void HAL_QSPI_ErrorCallback(QSPI_HandleTypeDef* h) { Stm32QspiBus::onDone(h, true); }

}  // extern "C"
