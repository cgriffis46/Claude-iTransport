#pragma once
#include <cstddef>
#include <cstdint>
#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

// One ESP32 I2C controller, shared by the EspIdfI2CTransport of every
// device on it (checked against ESP-IDF v5.3.2, esp_driver_i2c).
//
// Why a worker task, and not the driver's own asynchronous mode: in
// v5.3.2 a bus made with trans_queue_depth > 0 calls on_trans_done only
// when a transfer succeeds. A NACK or a timeout never reaches it, the
// driver itself logs that asynchronous use is experimental because "user
// cannot get bus error from API", and it can't be mixed with
// i2c_master_probe() (i2c_master.c, s_i2c_master_isr_handler_default and
// i2c_new_master_bus). An absent or failed chip would look like a
// transfer that never ends. So the bus is made synchronous
// (trans_queue_depth 0) and a worker task runs each transfer with the
// driver's blocking call and its timeout, then reports the outcome,
// NACKs and timeouts included, through BusTransport::onTransferComplete()
// the way a bus interrupt does on the STM32. The caller never waits:
// a transport hands the worker a request through a one-slot queue and
// returns. Only the worker blocks, as EspIdfUartTransport's writer does.
//
//   EspIdfI2CBus::Config bc;
//   bc.port = 0; bc.sdaPin = 8; bc.sclPin = 9;
//   static EspIdfI2CBus i2c0(bc);
//   static xgzp6857d<EspIdfI2CTransport> pressure(param, i2c0, XGZP6857D_ADDR);
//   i2c0.begin();            // the bus and its worker
//   pressure.begin();        // the device on it (EspIdfI2CTransport::begin)
//
// The bus mutex every transport on this bus shares is made in the
// constructor (static storage, no heap), so transports can be
// constructed straight after the bus, before begin().
class EspIdfI2CBus {
public:
    struct Config {
        i2c_port_num_t port = 0;
        int            sdaPin = -1;
        int            sclPin = -1;
        bool           internalPullups = false;   // ~45 kOhm: fit real pull-ups (general knowledge)
        int            xferTimeoutMs = 50;        // one transfer, in the worker
        UBaseType_t    taskPriority = 10;
        uint32_t       taskStackBytes = 3072;     // ESP-IDF counts stacks in bytes
    };

    enum class Op : uint8_t { Write, WriteRead, Read };

    // One transfer. The buffers belong to the transport and stay valid
    // until it sees the transfer land.
    struct Request {
        i2c_master_dev_handle_t dev = nullptr;
        Op             op = Op::Write;
        const uint8_t* tx = nullptr;
        size_t         txLen = 0;
        uint8_t*       rx = nullptr;
        size_t         rxLen = 0;
    };

    explicit EspIdfI2CBus(const Config& config);
    EspIdfI2CBus(const EspIdfI2CBus&) = delete;
    EspIdfI2CBus& operator=(const EspIdfI2CBus&) = delete;

    // The controller (synchronous mode), the request queue and the
    // worker. ESP_OK, or the first error.
    esp_err_t begin();

    i2c_master_bus_handle_t handle() const { return bus_; }
    SemaphoreHandle_t mutex() const { return mutex_; }
    const Config& config() const { return config_; }

    // From a transport, holding the bus mutex: queue the transfer for
    // the worker. Never waits; false if the bus isn't begun or a
    // transfer is already queued (which the mutex rules out).
    bool submit(const Request& r);

    // One pass of the worker's loop, public for the host test: waits up
    // to `wait` ticks for a request, runs it and reports it. True if a
    // request ran.
    bool pump(TickType_t wait);

    uint32_t transfers() const { return transfers_; }
    uint32_t failures() const { return failures_; }
    esp_err_t lastError() const { return lastError_; }

private:
    static void task(void* self);

    Config                  config_;
    StaticSemaphore_t       mutexStorage_;
    SemaphoreHandle_t       mutex_ = nullptr;
    i2c_master_bus_handle_t bus_ = nullptr;
    QueueHandle_t           queue_ = nullptr;
    TaskHandle_t            task_ = nullptr;
    Request                 current_;
    uint32_t                transfers_ = 0;
    uint32_t                failures_ = 0;
    esp_err_t               lastError_ = ESP_OK;
};
