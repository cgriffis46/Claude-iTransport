#pragma once
#include <cstdint>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "cmsis_os2.h"
#include "OneWireUartTransport.h"
#include "FreeRtosTransport.h"

// 1-Wire on an ESP32 UART (checked against ESP-IDF v5.3.2,
// esp_driver_uart and esp_driver_gpio): OneWireUartTransport's slots, one
// UART character each (Maxim application note 214), sent and heard back
// through ESP-IDF's UART driver, so the DS18B20 driver runs on an ESP32 as
// it does on an STM32. The same split as EspIdfI2CBus/EspIdfI2CTransport:
//
//   EspIdfOneWireBus::Config oc;
//   oc.port = UART_NUM_2; oc.txPin = 17; oc.rxPin = 18;
//   static EspIdfOneWireBus wire(oc);
//   wire.begin();                                  // ESP_OK, or the driver's error
//   osMutexId_t m = osMutexNew(nullptr);           // one per 1-Wire bus
//   static DS18B20::xds18b20<EspIdfOneWireTransport> water(&wire, m);
//
// ESP-IDF's UART driver reports neither "transmit finished" nor "n
// characters received" through a callback, so, as EspIdfI2CBus does, the bus
// has a worker task that does the waiting: it sends the slots
// (uart_write_bytes(), no TX ring buffer, so it returns once they are in the
// 128 character FIFO), reads the same number back with a timeout, and
// reports through OneWireUartTransport::onUartTxComplete()/onUartRxComplete(),
// or onUartError() if the echo is short. The thread that issued the
// operation never waits on the UART: it sleeps in isBusy() on
// FreeRtosTransport's thread flag, which the worker's report sets.
//
// Wiring: two pins, both on the 1-Wire line, with the usual 4.7 kOhm
// pull-up to 3.3 V (general knowledge). TX is open drain; RX listens.
// ESP-IDF v5.3.2's uart_set_pin() makes the RX pin an input
// (gpio_set_direction(rx, GPIO_MODE_INPUT)), so one pin can't do both. The
// order of set-up matters and is what begin() does:
// gpio_set_direction(tx, GPIO_MODE_OUTPUT_OD) first, because it routes the
// pin back to plain GPIO output (gpio_output_enable() in gpio.c connects
// SIG_GPIO_OUT_IDX), then uart_set_pin(), which routes the UART's TX signal
// to it and leaves the open drain bit alone. Use pins that are not the
// UART's IOMUX pins, so that routing goes through the GPIO matrix as
// described. Read from ESP-IDF's uart.c and gpio.c; not tried on a chip.
class EspIdfOneWireBus {
public:
    struct Config {
        uart_port_t port = UART_NUM_2;
        int         txPin = -1;            // open drain, to the line
        int         rxPin = -1;            // to the line
        uint32_t    echoTimeoutMs = 50;    // a 16 byte read is 128 slots, ~11 ms at 115200 baud
        UBaseType_t taskPriority = 10;     // the worker
        uint32_t    taskStackBytes = 3072; // ESP-IDF counts stacks in bytes
    };

    explicit EspIdfOneWireBus(const Config& config) : config_(config) {}
    EspIdfOneWireBus(const EspIdfOneWireBus&) = delete;
    EspIdfOneWireBus& operator=(const EspIdfOneWireBus&) = delete;

    // The pins, the UART (8N1 at the reset rate, no TX ring buffer), the
    // job queue and the worker. ESP_OK, or the first error; until then
    // every operation is refused.
    esp_err_t begin();
    bool started() const { return jobs_ != nullptr; }

    // For EspIdfOneWireTransport, with the bus mutex held and the worker
    // idle: change the UART's rate; drop anything already received.
    bool setBaud(uint32_t baud);
    void flushInput();

    // An operation for the worker: send n slots and hear n back into rx.
    // Never waits; false if not started or one is already queued (can't
    // happen while the bus mutex is used).
    bool submit(const uint8_t* tx, uint8_t* rx, uint16_t n);

    // One pass of the worker's loop, public for the host test: waits up to
    // `wait` ticks for an operation, runs it and reports it. True if one ran.
    bool pump(TickType_t wait);

    uint32_t echoFailures() const { return echoFailures_; }   // short or missing echoes
    const Config& config() const { return config_; }

private:
    struct Job {
        const uint8_t* tx;
        uint8_t*       rx;
        uint16_t       n;
    };
    static void workerTask(void* self);
    TickType_t echoTicks() const;

    Config        config_;
    QueueHandle_t jobs_ = nullptr;
    TaskHandle_t  worker_ = nullptr;
    uint32_t      echoFailures_ = 0;
};

// The transport a driver is built on, one per bus (one device on it,
// addressed with Skip ROM: see iTransportOneWire). The same constructor
// shape as Stm32HalOneWireTransport: (bus, mutex), the mutex from
// osMutexNew() before this is constructed (EspIdfCmsisOs2.cpp).
class EspIdfOneWireTransport : public FreeRtosTransport<OneWireUartTransport> {
public:
    EspIdfOneWireTransport(EspIdfOneWireBus* bus, osMutexId_t busMutex)
        : FreeRtosTransport<OneWireUartTransport>(bus, busMutex) {}

protected:
    bool halSetBaud(uint32_t baud) override;
    bool halReceive(uint8_t* rx, uint16_t n) override;
    bool halTransmit(uint8_t* tx, uint16_t n) override;
    void halAbort() override;

private:
    EspIdfOneWireBus* bus() const { return static_cast<EspIdfOneWireBus*>(busHandle_); }
    uint8_t*  rx_ = nullptr;               // from halReceive(), for the next halTransmit()
    uint16_t  rxN_ = 0;
};
