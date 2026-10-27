#pragma once
#include <cstddef>
#include <cstdint>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "cmsis_os2.h"
#include "I2CTransport.h"
#include "FreeRtosTransport.h"

// I2C on an ESP32 through ESP-IDF's i2c_master driver (checked against
// ESP-IDF v5.3.2, esp_driver_i2c), for any chip it supports.
//
// ESP-IDF's synchronous i2c_master calls block their caller until the
// transfer ends. So each bus has a worker task (EspIdfI2CBus): a
// transport's hal*() call only queues the transfer (one at a time: the
// transport holds the bus mutex until it lands), the worker runs it and
// ends it with BusTransport::onTransferComplete(), and the thread that
// issued it is woken by FreeRtosTransport's thread flag, as the STM32's
// I2C interrupt wakes it. The same idea as EspIdfUartTransport's writer
// task.
//
// Every transfer ends within xferTimeoutMs: ESP-IDF stops it there
// (ESP_ERR_INVALID_STATE or ESP_ERR_TIMEOUT), resets its state machine
// and clears the bus before the next one, by itself. A NACK fails the
// transfer (ESP-IDF also logs an error under the tag "i2c.master" for
// each; a sensor that NACKs while it measures, like the HTU21D, makes a
// lot of them: esp_log_level_set("i2c.master", ESP_LOG_NONE)).
//
// ESP-IDF needs a device handle per address; the bus makes one the first
// time an address is used (at most kMaxDevices) and keeps it.
//
//   EspIdfI2CBus::Config c;
//   c.port = I2C_NUM_0; c.sdaPin = 8; c.sclPin = 9;
//   static EspIdfI2CBus bus(c);
//   bus.begin();                                   // ESP_OK, or the driver's error
//   osMutexId_t m = osMutexNew(nullptr);           // one per bus (EspIdfCmsisOs2.cpp)
//   xSHT31<EspIdfI2CTransport> sht(param, &bus, 0x44, m);
//
// The CMSIS-RTOS2 calls come from hw/esp32's EspIdfCmsisOs2.cpp. No
// SENSOR_FW_HARDWARE value: an ESP-IDF application compiles this in its
// own component. Host test: test/esp32/esp32_i2c_test.cpp behind
// stand-in ESP-IDF headers.
class EspIdfI2CBus {
public:
    static constexpr size_t kMaxDevices = 16;

    struct Config {
        i2c_port_num_t port = I2C_NUM_0;
        int         sdaPin = -1;
        int         sclPin = -1;
        uint32_t    sclHz = 100000;
        bool        internalPullups = false;   // ~45k: too weak for 100 kHz on their own
        int         xferTimeoutMs = 50;        // one transfer, start to stop
        uint32_t    sclWaitUs = 0;             // clock stretching allowed; 0 is ESP-IDF's default
        UBaseType_t taskPriority = 10;         // the worker
        uint32_t    taskStackBytes = 3072;     // ESP-IDF counts stacks in bytes
    };

    explicit EspIdfI2CBus(const Config& config) : config_(config) {}
    EspIdfI2CBus(const EspIdfI2CBus&) = delete;
    EspIdfI2CBus& operator=(const EspIdfI2CBus&) = delete;

    // Creates the ESP-IDF bus on the pins, the job queue and the worker.
    // ESP_OK, or the first error.
    esp_err_t begin();

    // Blocking transfers for whoever holds the bus mutex and has nothing
    // in flight (a bus scan): they run in the caller's task. ESP_OK, or
    // the driver's error (ESP_ERR_NOT_FOUND: no ACK, for probe()).
    esp_err_t probe(uint8_t addr7, int timeoutMs);
    esp_err_t readRegs(uint8_t addr7, uint8_t reg, uint8_t* buf, size_t len, int timeoutMs);
    esp_err_t write(uint8_t addr7, const uint8_t* buf, size_t len, int timeoutMs);
    esp_err_t read(uint8_t addr7, uint8_t* buf, size_t len, int timeoutMs);

    // ESP-IDF's i2c_master_bus_reset(): the controller's state machine
    // reset and the bus cleared (9 clocks and a STOP). Bus mutex held.
    esp_err_t reset();

    i2c_master_bus_handle_t handle() const { return bus_; }
    const Config& config() const { return config_; }

    // A transfer for the worker, from EspIdfI2CTransport.
    enum class Op : uint8_t { MemWrite, MemRead, Transmit, Receive };
    struct Job {
        Op       op;
        uint8_t  addr7;
        uint8_t  reg;
        uint8_t* data;     // stays valid until the transfer lands
        uint16_t len;
    };
    // Queues a job without waiting; false if the worker isn't running or
    // one is already queued (can't happen while the bus mutex is used).
    bool submit(const Job& job);

    // One pass of the worker's loop, public for the host test: waits up to
    // `wait` ticks for a job, runs it, and ends it with
    // BusTransport::onTransferComplete(this, failed). True if one ran.
    bool pump(TickType_t wait);

    uint32_t failures() const { return failures_; }        // transfers that failed
    esp_err_t lastError() const { return lastError_; }     // the last failure's code

private:
    static void workerTask(void* self);
    // The address's device handle, made the first time; null if the table
    // is full or ESP-IDF refused.
    i2c_master_dev_handle_t device(uint8_t addr7);
    esp_err_t run(const Job& job);

    struct Device {
        uint8_t                 addr7;
        i2c_master_dev_handle_t handle;
    };

    Config                  config_;
    i2c_master_bus_handle_t bus_ = nullptr;
    QueueHandle_t           jobs_ = nullptr;
    TaskHandle_t            worker_ = nullptr;
    SemaphoreHandle_t       devLock_ = nullptr;   // the device table: worker and scan
    Device                  devices_[kMaxDevices] = {};
    size_t                  nDevices_ = 0;
    uint8_t                 tx_[1 + ISensorTransport::kMaxWriteLen] = {0};   // register + data, the worker's
    uint32_t                failures_ = 0;
    esp_err_t               lastError_ = ESP_OK;
};

// The transport a driver is built on: one per device, all of a bus's
// sharing its EspIdfI2CBus and its mutex (osMutexNew(), before this is
// constructed). The same constructor shape as Stm32HalI2CTransport:
// (bus, 7-bit address, mutex).
class EspIdfI2CTransport : public FreeRtosTransport<I2CTransport> {
public:
    EspIdfI2CTransport(EspIdfI2CBus* bus, uint8_t deviceAddr7bit, osMutexId_t busMutex)
        : FreeRtosTransport<I2CTransport>(bus, deviceAddr7bit, busMutex) {}

protected:
    bool halMemWrite(uint8_t reg, uint8_t* pData, uint16_t size) override;
    bool halMemRead(uint8_t reg, uint8_t* pData, uint16_t size) override;
    bool halMasterTransmit(uint8_t* pData, uint16_t size) override;
    bool halMasterReceive(uint8_t* pData, uint16_t size) override;
    // Blocking (ESP-IDF's probe), `timeout` ms a trial, under the bus
    // mutex, as Stm32HalI2CTransport's HAL_I2C_IsDeviceReady is.
    bool halIsDeviceReady(uint32_t trials, uint32_t timeout) override;

private:
    EspIdfI2CBus* bus() const { return static_cast<EspIdfI2CBus*>(busHandle_); }
    uint8_t addr7() const { return static_cast<uint8_t>(devAddr8bit_ >> 1); }
    bool submit(EspIdfI2CBus::Op op, uint8_t reg, uint8_t* data, uint16_t len);
};
