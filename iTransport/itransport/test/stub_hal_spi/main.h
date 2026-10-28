// A small simulation of the STM32 HAL SPI and GPIO calls, standing in
// for a CubeMX project's main.h (which pulls in the family's HAL), so
// the real Stm32HalSpiBlockTransport and Stm32SpiItCallbacks sources
// build and run on a PC.
//
// What matters is copied from ST's stm32l4xx_hal_spi.c (V1.18.2's HAL,
// read): in full-duplex master mode HAL_SPI_Receive_IT() and
// HAL_SPI_Receive_DMA() call HAL_SPI_TransmitReceive_*(hspi, pData,
// pData, Size), so the receive buffer's own contents go out on MOSI
// while it fills. Everything else is the least the transport touches.
#pragma once
#include <cstdint>
#include <functional>
#include <vector>

typedef enum { HAL_OK = 0x00U, HAL_ERROR = 0x01U, HAL_BUSY = 0x02U, HAL_TIMEOUT = 0x03U } HAL_StatusTypeDef;
typedef enum { GPIO_PIN_RESET = 0U, GPIO_PIN_SET } GPIO_PinState;
typedef struct { uint32_t odr; } GPIO_TypeDef;
void HAL_GPIO_WritePin(GPIO_TypeDef* port, uint16_t pin, GPIO_PinState state);

typedef struct { volatile uint32_t SR; volatile uint32_t DR; } SPI_TypeDef;
#define SPI_SR_RXNE 0x00000001U
typedef struct { int dummy; } DMA_HandleTypeDef;
typedef struct {
    SPI_TypeDef*       Instance;
    DMA_HandleTypeDef* hdmatx;
    DMA_HandleTypeDef* hdmarx;
} SPI_HandleTypeDef;
#define __HAL_SPI_CLEAR_OVRFLAG(h) ((void)(h))

HAL_StatusTypeDef HAL_SPI_Transmit_IT(SPI_HandleTypeDef* hspi, uint8_t* pData, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef* hspi, uint8_t* pData, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_Receive_IT(SPI_HandleTypeDef* hspi, uint8_t* pData, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_Receive_DMA(SPI_HandleTypeDef* hspi, uint8_t* pData, uint16_t Size);
HAL_StatusTypeDef HAL_SPI_TransmitReceive_IT(SPI_HandleTypeDef* hspi, uint8_t* pTx, uint8_t* pRx, uint16_t Size);

extern "C" {
void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_TxRxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_RxCpltCallback(SPI_HandleTypeDef* hspi);
void HAL_SPI_ErrorCallback(SPI_HandleTypeDef* hspi);
}

// The test's side: the bytes each call put on MOSI, the chip's answer
// for each byte clocked, and the interrupt that ends a transfer.
struct FakeSpiCall {
    bool rx;                        // a receive (HAL_SPI_Receive_*)
    bool dma;
    bool csLow;                     // chip-select low when it started
    std::vector<uint8_t> mosi;      // what went out
};
struct FakeSpi {
    std::vector<FakeSpiCall> calls;
    std::function<uint8_t(uint8_t)> chip = [](uint8_t) { return uint8_t(0x5A); };  // MISO for each MOSI byte
    bool csLow = false;
    bool pending = false;
    bool pendingRx = false;
};
extern FakeSpi g_fakeSpi;
void fakeSpiIrq(SPI_HandleTypeDef* hspi);   // the pending transfer's completion interrupt
