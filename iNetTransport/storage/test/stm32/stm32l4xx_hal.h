/*
 * stm32l4xx_hal.h (stand-in)
 *
 *  For QspiNorFlash_hal_test: ST's real stm32l4xx_hal_def.h and
 *  stm32l4xx_hal_qspi.h (from STM32L4_HAL_DIR) over the stand-in register
 *  definitions, and the few HAL functions the QSPI driver calls from
 *  elsewhere (SimQuadSpi.cpp).
 */
#ifndef STM32L4XX_HAL_STANDIN_H_
#define STM32L4XX_HAL_STANDIN_H_

#define HAL_QSPI_MODULE_ENABLED
#define USE_HAL_QSPI_REGISTER_CALLBACKS 0U
#define assert_param(expr) ((void)0U)

#include "stm32l4xx_hal_def.h"   // ST's own
#include "stm32l4xx_hal_dma.h"   // the stand-in
#include "stm32l4xx_hal_qspi.h"  // ST's own

#ifdef __cplusplus
extern "C" {
#endif
uint32_t HAL_GetTick(void);
#ifdef __cplusplus
}
#endif

#endif
