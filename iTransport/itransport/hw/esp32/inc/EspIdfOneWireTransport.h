#pragma once
#include <cstdint>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "OneWireUartTransport.h"
#include "EspIdfBusTransport.h"

// 1-Wire on an ESP32 UART (checked against ESP-IDF v5.3.2,
// esp_driver_uart and esp_driver_gpio): OneWireUartTransport's slots,
// one UART character each (Maxim application note 214), sent and heard
// back through ESP-IDF's UART driver. So ds18b20<EspIdfOneWireTransport>
// runs on an ESP32 as it does on an STM32:
//
//   EspIdfOneWireTransport::Config oc;
//   oc.port = UART_NUM_2; oc.txPin = 17; oc.rxPin = 18;
//   static DS18B20::ds18b20<EspIdfOneWireTransport> water(oc);
//   water.begin();             // EspIdfOneWireTransport::begin()
//
// ESP-IDF's driver reports neither "transmit finished" nor "n characters
// received" as callbacks, so, as in EspIdfI2CBus, a worker task does the
// waiting: it sends the slots (uart_write_bytes(), no TX ring buffer, so
// it returns once they are in the 128 character FIFO), reads the same
// number back with a timeout, and reports through onUartTxComplete() /
// onUartRxComplete(), or onUartError() if the echo is short. The task
// that issued the operation never waits on the UART; it sleeps in
// isBusy() on notification slot 1 (EspIdfBusTransport).
//
// Wiring: two pins, both on the 1-Wire line, with the usual 4.7 kOhm
// pull-up to 3.3 V (general knowledge). TX is open drain; RX listens.
// ESP-IDF v5.3.2's uart_set_pin() makes the RX pin an input, so one pin
// can't do both. The order of set-up matters and is what begin() does:
// gpio_set_direction(tx, GPIO_MODE_OUTPUT_OD) first, because it routes
// the pin back to plain GPIO output (gpio_output_enable() in gpio.c),
// then uart_set_pin(), which routes the UART's TX signal to it and
// leaves open drain on. Use pins that are not the UART's IOMUX pins, so
// the routing goes through the GPIO matrix as described (read from
// uart.c, not tried on a chip).
//
// The bus mutex is made in the constructor (static storage), before
// the base class needs it; see EspIdfStaticMutex.
struct EspIdfStaticMutex {
    EspIdfStaticMutex() : mutex(xSemaphoreCreateMutexStatic(&storage)) {}
    StaticSemaphore_t storage;
    SemaphoreHandle_t mutex;
};

class EspIdfOneWireTransport : private EspIdfStaticMutex,
                               public EspIdfBusTransport<OneWireUartTransport> {
public:
    struct Config {
        uart_port_t port = UART_NUM_2;
        int         txPin = -1;            // open drain, to the line
        int         rxPin = -1;            // to the line
        uint32_t    echoTimeoutMs = 50;    // a full 16 byte read is ~11 ms at 115200 baud
        UBaseType_t taskPriority = 10;
        uint32_t    taskStackBytes = 3072; // ESP-IDF counts stacks in bytes
    };

    explicit EspIdfOneWireTransport(const Config& config);
    EspIdfOneWireTransport(const EspIdfOneWireTransport&) = delete;
    EspIdfOneWireTransport& operator=(const EspIdfOneWireTransport&) = delete;

    // The pins, the UART (8N1 at the reset rate, no TX ring buffer), the
    // job queue and the worker. ESP_OK, or the first error. Until then
    // every operation is refused.
    esp_err_t begin();

    // One pass of the worker's loop, public for the host test: waits up
    // to `wait` ticks for an operation, runs it and reports it.
    bool pump(TickType_t wait);

    uint32_t echoFailures() const { return echoFailures_; }

protected:
    bool halSetBaud(uint32_t baud) override;
    bool halReceive(uint8_t* rx, uint16_t n) override;
    bool halTransmit(uint8_t* tx, uint16_t n) override;
    void halAbort() override;

private:
    struct Job {
        const uint8_t* tx;
        uint8_t*       rx;
        uint16_t       n;
    };
    static void task(void* self);
    TickType_t echoTicks() const;

    Config        config_;
    QueueHandle_t queue_ = nullptr;
    TaskHandle_t  task_ = nullptr;
    uint8_t*      rx_ = nullptr;      // from halReceive(), for the next halTransmit()
    uint16_t      rxN_ = 0;
    Job           job_;
    uint32_t      echoFailures_ = 0;
};
