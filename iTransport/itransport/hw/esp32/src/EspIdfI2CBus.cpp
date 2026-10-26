#include "EspIdfI2CBus.h"
#include <cstring>
#include "BusTransport.h"

EspIdfI2CBus::EspIdfI2CBus(const Config& config) : config_(config) {
    mutex_ = xSemaphoreCreateMutexStatic(&mutexStorage_);
}

esp_err_t EspIdfI2CBus::begin() {
    if (bus_ != nullptr) return ESP_ERR_INVALID_STATE;
    i2c_master_bus_config_t bc;
    std::memset(&bc, 0, sizeof bc);   // the clock source sits in an anonymous union
    bc.i2c_port = config_.port;
    bc.sda_io_num = static_cast<gpio_num_t>(config_.sdaPin);
    bc.scl_io_num = static_cast<gpio_num_t>(config_.sclPin);
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;         // the value ESP-IDF's documentation gives as typical
    bc.intr_priority = 0;             // the driver's default
    bc.trans_queue_depth = 0;         // synchronous: errors are reported (see the header)
    bc.flags.enable_internal_pullup = config_.internalPullups ? 1 : 0;
    esp_err_t err = i2c_new_master_bus(&bc, &bus_);
    if (err != ESP_OK) {
        bus_ = nullptr;
        return err;
    }
    queue_ = xQueueCreate(1, sizeof(Request));
    if (queue_ == nullptr) return ESP_ERR_NO_MEM;
    if (xTaskCreate(&EspIdfI2CBus::task, "i2c_bus", config_.taskStackBytes, this,
                    config_.taskPriority, &task_) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool EspIdfI2CBus::submit(const Request& r) {
    if (queue_ == nullptr || r.dev == nullptr) return false;
    return xQueueSend(queue_, &r, 0) == pdTRUE;   // never waits
}

bool EspIdfI2CBus::pump(TickType_t wait) {
    if (queue_ == nullptr || xQueueReceive(queue_, &current_, wait) != pdTRUE) return false;
    const int t = config_.xferTimeoutMs;
    esp_err_t err = ESP_ERR_INVALID_ARG;
    switch (current_.op) {
    case Op::Write:
        err = i2c_master_transmit(current_.dev, current_.tx, current_.txLen, t);
        break;
    case Op::WriteRead:
        err = i2c_master_transmit_receive(current_.dev, current_.tx, current_.txLen,
                                          current_.rx, current_.rxLen, t);
        break;
    case Op::Read:
        err = i2c_master_receive(current_.dev, current_.rx, current_.rxLen, t);
        break;
    }
    ++transfers_;
    if (err != ESP_OK) {
        ++failures_;
        lastError_ = err;
    }
    // What the bus interrupt does on the STM32. The transport waiting on
    // this bus is woken through EspIdfBusTransport.
    BusTransport::onTransferComplete(this, err != ESP_OK);
    return true;
}

void EspIdfI2CBus::task(void* self) {
    for (;;) static_cast<EspIdfI2CBus*>(self)->pump(portMAX_DELAY);
}
