/*
 * stm32l4xx_hal_dma.h (stand-in)
 *
 *  What stm32l4xx_hal_qspi.c needs of the DMA HAL to compile: the handle's
 *  fields it touches and the functions it calls. QspiNorFlash_hal_test uses
 *  no DMA (Stm32QspiBus runs on interrupts), so none of it is ever called
 *  (the functions abort if they are). Written here, not ST's.
 */
#ifndef STM32L4XX_HAL_DMA_STANDIN_H_
#define STM32L4XX_HAL_DMA_STANDIN_H_

#include <stdint.h>

typedef struct { volatile uint32_t CCR; } DMA_Channel_TypeDef;
typedef struct { uint32_t Direction; uint32_t PeriphDataAlignment; } DMA_InitTypeDef;
typedef struct __DMA_HandleTypeDef {
	DMA_Channel_TypeDef* Instance;
	DMA_InitTypeDef Init;
	void* Parent;
	void (*XferCpltCallback)(struct __DMA_HandleTypeDef*);
	void (*XferHalfCpltCallback)(struct __DMA_HandleTypeDef*);
	void (*XferErrorCallback)(struct __DMA_HandleTypeDef*);
	void (*XferAbortCallback)(struct __DMA_HandleTypeDef*);
} DMA_HandleTypeDef;

#define DMA_CCR_EN                0x1U
#define DMA_CCR_DIR               0x10U
#define DMA_PERIPH_TO_MEMORY      0x00000000U
#define DMA_MEMORY_TO_PERIPH      DMA_CCR_DIR
#define DMA_PDATAALIGN_BYTE       0x00000000U
#define DMA_PDATAALIGN_HALFWORD   0x00000100U
#define DMA_PDATAALIGN_WORD       0x00000200U
#define __HAL_DMA_DISABLE(h)      ((h)->Instance->CCR &= ~DMA_CCR_EN)

#ifdef __cplusplus
extern "C" {
#endif
HAL_StatusTypeDef HAL_DMA_Init(DMA_HandleTypeDef* h);
HAL_StatusTypeDef HAL_DMA_Start_IT(DMA_HandleTypeDef* h, uint32_t src, uint32_t dst, uint32_t len);
HAL_StatusTypeDef HAL_DMA_Abort(DMA_HandleTypeDef* h);
HAL_StatusTypeDef HAL_DMA_Abort_IT(DMA_HandleTypeDef* h);
#ifdef __cplusplus
}
#endif

#endif
