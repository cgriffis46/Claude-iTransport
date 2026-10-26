/*
 * stm32l4xx_hal.h (stand-in)
 *
 *  For the host test: ST's real stm32l4xx_hal_can.h (from
 *  STM32L4_HAL_DIR) over the stand-in register definitions, and the few
 *  HAL functions it calls from elsewhere, provided by stm32_hal_sim.cpp.
 */
#ifndef STM32L4XX_HAL_STANDIN_H_
#define STM32L4XX_HAL_STANDIN_H_

#define HAL_CAN_MODULE_ENABLED
#define USE_HAL_CAN_REGISTER_CALLBACKS 0U
#define assert_param(expr) ((void)0U)

#include "stm32l4xx_hal_def.h"   // ST's own, from STM32L4_HAL_DIR/Inc
#include "stm32l4xx_hal_can.h"

#ifdef __cplusplus
extern "C" {
#endif
uint32_t HAL_GetTick(void);
uint32_t HAL_RCC_GetPCLK1Freq(void);
#ifdef __cplusplus
}
#endif

#endif
