#include "EspIdfOneWireTransport.h"
#include <cstring>

// The bus handle the worker reports with is the transport itself: one
// UART, one 1-Wire bus, one transport.
EspIdfOneWireTransport::EspIdfOneWireTransport(const Config& config)
    : EspIdfStaticMutex(),
      EspIdfBusTransport<OneWireUartTransport>(this, EspIdfStaticMutex::mutex),
      config_(config) {}

esp_err_t EspIdfOneWireTransport::begin() {
    if (queue_ != nullptr) return ESP_ERR_INVALID_STATE;
    // Open drain before uart_set_pin(): see the header.
    esp_err_t err = gpio_set_direction(static_cast<gpio_num_t>(config_.txPin), GPIO_MODE_OUTPUT_OD);
    if (err != ESP_OK) return err;

    uart_config_t uc;
    std::memset(&uc, 0, sizeof uc);
    uc.baud_rate  = static_cast<int>(kResetBaud);
    uc.data_bits  = UART_DATA_8_BITS;
    uc.parity     = UART_PARITY_DISABLE;
    uc.stop_bits  = UART_STOP_BITS_1;
    uc.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    uc.source_clk = UART_SCLK_DEFAULT;
    err = uart_param_config(config_.port, &uc);
    if (err != ESP_OK) return err;
    err = uart_set_pin(config_.port, config_.txPin, config_.rxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    // RX ring larger than the 128 character FIFO (the driver requires
    // it); no TX ring buffer, as in EspIdfUartTransport.
    err = uart_driver_install(config_.port, 256, 0, 0, nullptr, 0);
    if (err != ESP_OK) return err;

    QueueHandle_t q = xQueueCreate(1, sizeof(Job));
    if (q == nullptr) return ESP_ERR_NO_MEM;
    if (xTaskCreate(&EspIdfOneWireTransport::task, "onewire", config_.taskStackBytes, this,
                    config_.taskPriority, &task_) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    queue_ = q;
    return ESP_OK;
}

// From the issuing task, with the bus held and the worker idle.
bool EspIdfOneWireTransport::halSetBaud(uint32_t baud) {
    return queue_ != nullptr && uart_set_baudrate(config_.port, baud) == ESP_OK;
}

// Called first: remember where the echo goes. The worker arms nothing
// until the transmit is queued, so there is no echo to miss.
bool EspIdfOneWireTransport::halReceive(uint8_t* rx, uint16_t n) {
    if (queue_ == nullptr || rx == nullptr || n == 0) return false;
    rx_ = rx;
    rxN_ = n;
    return true;
}

bool EspIdfOneWireTransport::halTransmit(uint8_t* tx, uint16_t n) {
    if (queue_ == nullptr || tx == nullptr || n != rxN_) return false;
    Job j;
    j.tx = tx;
    j.rx = rx_;
    j.n = n;
    return xQueueSend(queue_, &j, 0) == pdTRUE;   // never waits
}

// After a failure, from the issuing task: drop anything heard late, so
// it isn't taken for the next operation's echo.
void EspIdfOneWireTransport::halAbort() {
    if (queue_ != nullptr) uart_flush_input(config_.port);
}

TickType_t EspIdfOneWireTransport::echoTicks() const {
    const uint32_t t = (config_.echoTimeoutMs * configTICK_RATE_HZ + 999u) / 1000u;   // rounded up
    return static_cast<TickType_t>(t ? t : 1);
}

bool EspIdfOneWireTransport::pump(TickType_t wait) {
    if (queue_ == nullptr || xQueueReceive(queue_, &job_, wait) != pdTRUE) return false;
    uart_flush_input(config_.port);                       // nothing stale in front of the echo
    const int sent = uart_write_bytes(config_.port, job_.tx, job_.n);
    int heard = -1;
    if (sent == static_cast<int>(job_.n)) {
        heard = uart_read_bytes(config_.port, job_.rx, job_.n, echoTicks());
    }
    if (heard == static_cast<int>(job_.n)) {
        // Every slot went out and came back: both halves of the
        // operation are over, in the order the STM32's interrupts give.
        onUartTxComplete(this);
        onUartRxComplete(this);
    } else {
        ++echoFailures_;
        onUartError(this);
    }
    return true;
}

void EspIdfOneWireTransport::task(void* self) {
    for (;;) static_cast<EspIdfOneWireTransport*>(self)->pump(portMAX_DELAY);
}
