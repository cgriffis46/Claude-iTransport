#include "EspIdfUartTransport.h"
#include <cstring>

esp_err_t EspIdfUartTransport::begin() {
    uart_config_t uc;
    std::memset(&uc, 0, sizeof uc);
    uc.baud_rate  = config_.baud;
    uc.data_bits  = UART_DATA_8_BITS;
    uc.parity     = UART_PARITY_DISABLE;
    uc.stop_bits  = UART_STOP_BITS_1;
    uc.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    uc.source_clk = UART_SCLK_DEFAULT;
    esp_err_t err = uart_param_config(config_.port, &uc);
    if (err != ESP_OK) return err;
    err = uart_set_pin(config_.port, config_.txPin, config_.rxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    // No TX ring buffer (0): see the header.
    err = uart_driver_install(config_.port, config_.rxBufferBytes, 0, 0, nullptr, 0);
    if (err != ESP_OK) return err;

    txQueue_ = xQueueCreate(config_.txQueueDepth, sizeof(TxItem));
    if (txQueue_ == nullptr) return ESP_ERR_NO_MEM;
    if (xTaskCreate(&EspIdfUartTransport::rxTask, "uart_rx", config_.taskStackBytes, this,
                    config_.taskPriority, &rxTask_) != pdPASS ||
        xTaskCreate(&EspIdfUartTransport::txTask, "uart_tx", config_.taskStackBytes, this,
                    config_.taskPriority, &txTask_) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool EspIdfUartTransport::write(const uint8_t* data, size_t len) {
    if (txQueue_ == nullptr || len == 0 || len > kMaxWrite) return false;
    TxItem item;
    item.len = static_cast<uint8_t>(len);
    std::memcpy(item.data, data, len);
    if (xQueueSend(txQueue_, &item, 0) != pdTRUE) {   // never waits
        ++dropped_;
        return false;
    }
    return true;
}

size_t EspIdfUartTransport::pumpRx(TickType_t wait) {
    // Wait for the first byte, then take what else is already buffered.
    int n = uart_read_bytes(config_.port, rxBuf_, 1, wait);
    if (n <= 0) return 0;
    size_t more = 0;
    if (uart_get_buffered_data_len(config_.port, &more) == ESP_OK && more > 0) {
        if (more > sizeof rxBuf_ - 1) more = sizeof rxBuf_ - 1;
        const int m = uart_read_bytes(config_.port, rxBuf_ + 1, static_cast<uint32_t>(more), 0);
        if (m > 0) n += m;
    }
    iTransportRxSink* sink = sink_.load(std::memory_order_acquire);
    if (sink) {
        for (int i = 0; i < n; ++i) sink->onByteReceived(rxBuf_[i]);
    }
    return static_cast<size_t>(n);
}

bool EspIdfUartTransport::pumpTx(TickType_t wait) {
    if (xQueueReceive(txQueue_, &txItem_, wait) != pdTRUE) return false;
    // Blocks (in this task only) until the bytes are in the TX FIFO.
    if (uart_write_bytes(config_.port, txItem_.data, txItem_.len) != static_cast<int>(txItem_.len)) {
        ++writeErrors_;
    }
    return true;
}

void EspIdfUartTransport::rxTask(void* self) {
    for (;;) static_cast<EspIdfUartTransport*>(self)->pumpRx(portMAX_DELAY);
}

void EspIdfUartTransport::txTask(void* self) {
    for (;;) static_cast<EspIdfUartTransport*>(self)->pumpTx(portMAX_DELAY);
}
