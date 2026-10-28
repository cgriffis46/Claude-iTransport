// The simulated HAL SPI behind stub_hal_spi/main.h.
#include "main.h"

FakeSpi g_fakeSpi;

void HAL_GPIO_WritePin(GPIO_TypeDef*, uint16_t, GPIO_PinState state) { g_fakeSpi.csLow = state == GPIO_PIN_RESET; }

static HAL_StatusTypeDef start(uint8_t* tx, uint8_t* rx, uint16_t n, bool isRx, bool dma) {
    if (g_fakeSpi.pending) return HAL_BUSY;
    FakeSpiCall c{isRx, dma, g_fakeSpi.csLow, {}};
    for (uint16_t i = 0; i < n; ++i) {
        const uint8_t out = tx[i];              // read before the answer lands: tx may be rx (ST's receive)
        c.mosi.push_back(out);
        const uint8_t in = g_fakeSpi.chip(out);
        if (rx) rx[i] = in;
    }
    g_fakeSpi.calls.push_back(c);
    g_fakeSpi.pending = true;
    g_fakeSpi.pendingRx = isRx;
    return HAL_OK;
}

HAL_StatusTypeDef HAL_SPI_Transmit_IT(SPI_HandleTypeDef*, uint8_t* p, uint16_t n) { return start(p, nullptr, n, false, false); }
HAL_StatusTypeDef HAL_SPI_Transmit_DMA(SPI_HandleTypeDef*, uint8_t* p, uint16_t n) { return start(p, nullptr, n, false, true); }
// ST: "if ((hspi->Init.Direction == SPI_DIRECTION_2LINES) && (hspi->Init.Mode == SPI_MODE_MASTER))
//      return HAL_SPI_TransmitReceive_IT(hspi, pData, pData, Size);" (and _DMA likewise).
HAL_StatusTypeDef HAL_SPI_Receive_IT(SPI_HandleTypeDef*, uint8_t* p, uint16_t n) { return start(p, p, n, true, false); }
HAL_StatusTypeDef HAL_SPI_Receive_DMA(SPI_HandleTypeDef*, uint8_t* p, uint16_t n) { return start(p, p, n, true, true); }
HAL_StatusTypeDef HAL_SPI_TransmitReceive_IT(SPI_HandleTypeDef*, uint8_t* tx, uint8_t* rx, uint16_t n) {
    return start(tx, rx, n, true, false);
}

void fakeSpiIrq(SPI_HandleTypeDef* hspi) {
    if (!g_fakeSpi.pending) return;
    g_fakeSpi.pending = false;
    if (g_fakeSpi.pendingRx) HAL_SPI_RxCpltCallback(hspi);
    else HAL_SPI_TxCpltCallback(hspi);
}
