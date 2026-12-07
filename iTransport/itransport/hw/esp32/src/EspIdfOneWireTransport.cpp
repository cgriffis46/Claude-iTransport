#include "EspIdfOneWireTransport.h"
#include <cstring>

esp_err_t EspIdfOneWireBus::begin() {
    if (jobs_ != nullptr) return ESP_ERR_INVALID_STATE;
    // Open drain before uart_set_pin(): see the header.
    esp_err_t err = gpio_set_direction(static_cast<gpio_num_t>(config_.txPin), GPIO_MODE_OUTPUT_OD);
    if (err != ESP_OK) return err;

    uart_config_t uc;
    std::memset(&uc, 0, sizeof uc);
    uc.baud_rate  = static_cast<int>(OneWireUartTransport::kResetBaud);
    uc.data_bits  = UART_DATA_8_BITS;
    uc.parity     = UART_PARITY_DISABLE;
    uc.stop_bits  = UART_STOP_BITS_1;
    uc.flow_ctrl  = UART_HW_FLOWCTRL_DISABLE;
    uc.source_clk = UART_SCLK_DEFAULT;
    err = uart_param_config(config_.port, &uc);
    if (err != ESP_OK) return err;
    err = uart_set_pin(config_.port, config_.txPin, config_.rxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    // An RX ring larger than the 128 character FIFO (the driver requires
    // that); no TX ring buffer, as in EspIdfUartTransport.
    err = uart_driver_install(config_.port, 256, 0, 0, nullptr, 0);
    if (err != ESP_OK) return err;

    // The queue before the worker: the worker's priority (10) is above most
    // callers', so it can run before xTaskCreate() returns, and it must find
    // its queue there. With the queue set afterwards, pump() returned at once
    // and the worker spun for ever, starving its core (seen in QEMU).
    jobs_ = xQueueCreate(1, sizeof(Job));
    if (jobs_ == nullptr) return ESP_ERR_NO_MEM;
    if (xTaskCreate(&EspIdfOneWireBus::workerTask, "onewire", config_.taskStackBytes, this,
                    config_.taskPriority, &worker_) != pdPASS) {
        vQueueDelete(jobs_);
        jobs_ = nullptr;                                 // not started: every operation refused
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool EspIdfOneWireBus::setBaud(uint32_t baud) {
    return jobs_ != nullptr && uart_set_baudrate(config_.port, baud) == ESP_OK;
}

void EspIdfOneWireBus::flushInput() {
    if (jobs_ != nullptr) uart_flush_input(config_.port);
}

bool EspIdfOneWireBus::submit(const uint8_t* tx, uint8_t* rx, uint16_t n) {
    if (jobs_ == nullptr || tx == nullptr || rx == nullptr || n == 0) return false;
    Job j;
    j.tx = tx;
    j.rx = rx;
    j.n = n;
    return xQueueSend(jobs_, &j, 0) == pdTRUE;   // never waits
}

TickType_t EspIdfOneWireBus::echoTicks() const {
    const uint32_t t = (config_.echoTimeoutMs * configTICK_RATE_HZ + 999u) / 1000u;   // rounded up
    return static_cast<TickType_t>(t ? t : 1);
}

bool EspIdfOneWireBus::pump(TickType_t wait) {
    Job job;
    if (jobs_ == nullptr || xQueueReceive(jobs_, &job, wait) != pdTRUE) return false;
    uart_flush_input(config_.port);                      // nothing stale in front of the echo
    const int sent = uart_write_bytes(config_.port, job.tx, job.n);
    int heard = -1;
    if (sent == static_cast<int>(job.n)) {
        heard = uart_read_bytes(config_.port, job.rx, job.n, echoTicks());
    }
    if (heard == static_cast<int>(job.n)) {
        // Every slot went out and came back: both halves of the operation
        // are over, reported in the order the STM32's interrupts give.
        OneWireUartTransport::onUartTxComplete(this);
        OneWireUartTransport::onUartRxComplete(this);
    } else {
        ++echoFailures_;
        OneWireUartTransport::onUartError(this);
    }
    return true;
}

void EspIdfOneWireBus::workerTask(void* self) {
    for (;;) static_cast<EspIdfOneWireBus*>(self)->pump(portMAX_DELAY);
}

// The transport: from the issuing thread, with the bus held.
bool EspIdfOneWireTransport::halSetBaud(uint32_t baud) {
    return bus()->setBaud(baud);
}

// Called first: remember where the echo goes. The worker reads nothing
// until the transmit is queued, so there is no echo to miss.
bool EspIdfOneWireTransport::halReceive(uint8_t* rx, uint16_t n) {
    if (!bus()->started() || rx == nullptr || n == 0) return false;
    rx_ = rx;
    rxN_ = n;
    return true;
}

bool EspIdfOneWireTransport::halTransmit(uint8_t* tx, uint16_t n) {
    if (n != rxN_) return false;
    return bus()->submit(tx, rx_, n);
}

// After a failure: drop anything heard late, so it isn't taken for the
// next operation's echo.
void EspIdfOneWireTransport::halAbort() {
    bus()->flushInput();
}
