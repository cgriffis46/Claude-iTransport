#include "EspIdfI2CTransport.h"
#include <cstring>

esp_err_t EspIdfI2CBus::begin() {
    i2c_master_bus_config_t bc;
    std::memset(&bc, 0, sizeof bc);
    bc.i2c_port = config_.port;
    bc.sda_io_num = static_cast<gpio_num_t>(config_.sdaPin);
    bc.scl_io_num = static_cast<gpio_num_t>(config_.sclPin);
    bc.clk_source = I2C_CLK_SRC_DEFAULT;
    bc.glitch_ignore_cnt = 7;                 // ESP-IDF's examples' value
    bc.trans_queue_depth = 0;                 // synchronous: the worker waits
    bc.flags.enable_internal_pullup = config_.internalPullups ? 1 : 0;
    esp_err_t err = i2c_new_master_bus(&bc, &bus_);
    if (err != ESP_OK) return err;

    devLock_ = xSemaphoreCreateMutex();
    jobs_ = xQueueCreate(1, sizeof(Job));
    if (devLock_ == nullptr || jobs_ == nullptr) return ESP_ERR_NO_MEM;
    if (xTaskCreate(&EspIdfI2CBus::workerTask, "i2c_worker", config_.taskStackBytes, this,
                    config_.taskPriority, &worker_) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

i2c_master_dev_handle_t EspIdfI2CBus::device(uint8_t addr7) {
    if (bus_ == nullptr || devLock_ == nullptr) return nullptr;
    xSemaphoreTake(devLock_, portMAX_DELAY);
    i2c_master_dev_handle_t h = nullptr;
    for (size_t i = 0; i < nDevices_; ++i) {
        if (devices_[i].addr7 == addr7) {
            h = devices_[i].handle;
            break;
        }
    }
    if (h == nullptr && nDevices_ < kMaxDevices) {
        i2c_device_config_t dc;
        std::memset(&dc, 0, sizeof dc);
        dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
        dc.device_address = addr7;
        dc.scl_speed_hz = config_.sclHz;
        dc.scl_wait_us = config_.sclWaitUs;
        if (i2c_master_bus_add_device(bus_, &dc, &h) == ESP_OK) {
            devices_[nDevices_++] = Device{addr7, h};
        } else {
            h = nullptr;
        }
    }
    xSemaphoreGive(devLock_);
    return h;
}

esp_err_t EspIdfI2CBus::probe(uint8_t addr7, int timeoutMs) {
    if (bus_ == nullptr) return ESP_ERR_INVALID_STATE;
    return i2c_master_probe(bus_, addr7, timeoutMs);
}

esp_err_t EspIdfI2CBus::readRegs(uint8_t addr7, uint8_t reg, uint8_t* buf, size_t len, int timeoutMs) {
    i2c_master_dev_handle_t d = device(addr7);
    if (d == nullptr) return ESP_ERR_NO_MEM;
    return i2c_master_transmit_receive(d, &reg, 1, buf, len, timeoutMs);
}

esp_err_t EspIdfI2CBus::write(uint8_t addr7, const uint8_t* buf, size_t len, int timeoutMs) {
    i2c_master_dev_handle_t d = device(addr7);
    if (d == nullptr) return ESP_ERR_NO_MEM;
    return i2c_master_transmit(d, buf, len, timeoutMs);
}

esp_err_t EspIdfI2CBus::read(uint8_t addr7, uint8_t* buf, size_t len, int timeoutMs) {
    i2c_master_dev_handle_t d = device(addr7);
    if (d == nullptr) return ESP_ERR_NO_MEM;
    return i2c_master_receive(d, buf, len, timeoutMs);
}

esp_err_t EspIdfI2CBus::reset() {
    if (bus_ == nullptr) return ESP_ERR_INVALID_STATE;
    return i2c_master_bus_reset(bus_);
}

bool EspIdfI2CBus::submit(const Job& job) {
    if (jobs_ == nullptr || worker_ == nullptr) return false;
    return xQueueSend(jobs_, &job, 0) == pdTRUE;   // never waits
}

esp_err_t EspIdfI2CBus::run(const Job& job) {
    i2c_master_dev_handle_t d = device(job.addr7);
    if (d == nullptr) return ESP_ERR_NO_MEM;
    const int t = config_.xferTimeoutMs;
    switch (job.op) {
    case Op::MemWrite:
        // The register and the data in one write: tx_ is the worker's own,
        // and the transport refuses more than kMaxWriteLen bytes.
        if (job.len > ISensorTransport::kMaxWriteLen) return ESP_ERR_INVALID_SIZE;
        tx_[0] = job.reg;
        std::memcpy(tx_ + 1, job.data, job.len);
        return i2c_master_transmit(d, tx_, 1u + job.len, t);
    case Op::MemRead:
        return i2c_master_transmit_receive(d, &job.reg, 1, job.data, job.len, t);
    case Op::Transmit:
        return i2c_master_transmit(d, job.data, job.len, t);
    case Op::Receive:
        return i2c_master_receive(d, job.data, job.len, t);
    }
    return ESP_ERR_INVALID_ARG;
}

bool EspIdfI2CBus::pump(TickType_t wait) {
    Job job;
    if (jobs_ == nullptr || xQueueReceive(jobs_, &job, wait) != pdTRUE) return false;
    const esp_err_t err = run(job);
    if (err != ESP_OK) {
        ++failures_;
        lastError_ = err;
    }
    BusTransport::onTransferComplete(this, err != ESP_OK);
    return true;
}

void EspIdfI2CBus::workerTask(void* self) {
    EspIdfI2CBus* bus = static_cast<EspIdfI2CBus*>(self);
    for (;;) bus->pump(portMAX_DELAY);
}

bool EspIdfI2CTransport::submit(EspIdfI2CBus::Op op, uint8_t reg, uint8_t* data, uint16_t len) {
    EspIdfI2CBus::Job job;
    job.op = op;
    job.addr7 = addr7();
    job.reg = reg;
    job.data = data;
    job.len = len;
    return bus()->submit(job);
}

bool EspIdfI2CTransport::halMemWrite(uint8_t reg, uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::MemWrite, reg, pData, size);
}

bool EspIdfI2CTransport::halMemRead(uint8_t reg, uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::MemRead, reg, pData, size);
}

bool EspIdfI2CTransport::halMasterTransmit(uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::Transmit, 0, pData, size);
}

bool EspIdfI2CTransport::halMasterReceive(uint8_t* pData, uint16_t size) {
    return submit(EspIdfI2CBus::Op::Receive, 0, pData, size);
}

bool EspIdfI2CTransport::halIsDeviceReady(uint32_t trials, uint32_t timeout) {
    for (uint32_t i = 0; i < trials; ++i) {
        if (bus()->probe(addr7(), static_cast<int>(timeout)) == ESP_OK) return true;
    }
    return false;
}
