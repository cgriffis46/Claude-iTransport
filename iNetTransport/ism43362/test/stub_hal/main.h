// Stands in for a CubeMX project's main.h in Stm32EsWifiSpiBus_test: the
// few HAL names Stm32EsWifiSpiBus.cpp and itransport's
// Stm32SpiItCallbacks.cpp use, with the same signatures as ST's L4 HAL
// (stm32l4xx_hal_spi.h, stm32l4xx_hal_gpio.h). The test defines them over
// a simulated wire to the module.
#pragma once
#include <cstdint>

typedef enum { HAL_OK = 0x00U, HAL_ERROR = 0x01U, HAL_BUSY = 0x02U, HAL_TIMEOUT = 0x03U } HAL_StatusTypeDef;
typedef enum { GPIO_PIN_RESET = 0U, GPIO_PIN_SET } GPIO_PinState;
typedef struct { int id; } GPIO_TypeDef;
typedef struct { int id; } SPI_HandleTypeDef;

void HAL_GPIO_WritePin(GPIO_TypeDef* port, uint16_t pin, GPIO_PinState state);
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef* port, uint16_t pin);
HAL_StatusTypeDef HAL_SPI_Transmit_IT(SPI_HandleTypeDef* hspi, uint8_t* pData, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_TransmitReceive_IT(SPI_HandleTypeDef* hspi, uint8_t* pTx, uint8_t* pRx, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_Abort(SPI_HandleTypeDef* hspi);

extern "C" {
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_RxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef* hspi);
}

// The core's cycle counter: each read moves it on by `step`.
struct FakeCycles {
	uint32_t v = 0, step = 8;
	operator uint32_t() { v += step; return v; }
};
struct FakeDwt { uint32_t CTRL; FakeCycles CYCCNT; };
struct FakeCoreDebug { uint32_t DEMCR; };
extern FakeDwt g_dwt;
extern FakeCoreDebug g_coreDebug;
extern uint32_t SystemCoreClock;
#define DWT (&g_dwt)
#define CoreDebug (&g_coreDebug)
#define CoreDebug_DEMCR_TRCENA_Msk (1UL << 24)
#define DWT_CTRL_CYCCNTENA_Msk 1UL
