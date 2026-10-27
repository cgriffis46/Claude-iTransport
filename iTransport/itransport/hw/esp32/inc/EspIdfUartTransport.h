#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "driver/uart.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "iTransport.h"

// iTransport on an ESP32's UART through ESP-IDF's UART driver (checked
// against ESP-IDF v5.3.2, esp_driver_uart). For any chip ESP-IDF
// supports: the ESP32, S3, C3, C6...
//
// write() never blocks: it copies the bytes into a small FreeRTOS queue
// (false if it is full) and a writer task hands them to
// uart_write_bytes(). The driver is installed without a TX ring buffer:
// with one, uart_write_bytes() can wait for ever on room that its
// free-size count (data bytes only, not the ring's item headers) said
// was there; without one it waits until the bytes are in the TX FIFO,
// which is the writer task's business, not the caller's.
//
// ESP-IDF's driver has no per-byte receive callback: a reader task
// waits in uart_read_bytes() for the first byte, takes whatever else is
// buffered, and hands each byte to the sink (iTransportRxSink) in that
// task. So the sink is called from a task, not an interrupt; the sinks
// in this codebase (rings with atomic indices) are fine either way.
//
//   EspIdfUartTransport::Config c;
//   c.port = UART_NUM_1; c.txPin = 4; c.rxPin = 5; c.baud = 115200;
//   static EspIdfUartTransport uart(c);
//   uart.begin();                        // ESP_OK, or the driver's error
//
// No SENSOR_FW_HARDWARE value: an ESP-IDF application compiles this file
// in its own component (see safeTransport's examples/esp32). Host test:
// test/esp32/esp32_uart_test.cpp behind stand-in ESP-IDF headers.
class EspIdfUartTransport : public iTransport {
public:
    // Bytes one write() may send: 128, what DebugLog and iDisplay's
    // xTerminal hand a UART at once (their TX buffers).
    static constexpr size_t kMaxWrite = 128;

    struct Config {
        uart_port_t port = UART_NUM_1;
        int         txPin = -1;               // UART_PIN_NO_CHANGE keeps the default
        int         rxPin = -1;
        int         baud = 115200;
        int         rxBufferBytes = 512;      // the driver's RX ring (more than the 128 byte FIFO)
        UBaseType_t txQueueDepth = 4;         // writes waiting for the writer task
        UBaseType_t taskPriority = 10;        // reader and writer tasks
        uint32_t    taskStackBytes = 3072;    // ESP-IDF counts stacks in bytes
    };

    explicit EspIdfUartTransport(const Config& config) : config_(config) {}
    EspIdfUartTransport(const EspIdfUartTransport&) = delete;
    EspIdfUartTransport& operator=(const EspIdfUartTransport&) = delete;

    // Configures the UART (8N1, no flow control), its pins and the
    // driver, and starts the two tasks. ESP_OK, or the first error.
    esp_err_t begin();

    bool write(const uint8_t* data, size_t len) override;
    void setRxSink(iTransportRxSink& sink) override { sink_.store(&sink, std::memory_order_release); }

    // One pass of each task's loop, public for the host test: waits up
    // to `wait` ticks for a byte (or a queued write) and handles it.
    size_t pumpRx(TickType_t wait);
    bool   pumpTx(TickType_t wait);

    uint32_t droppedWrites() const { return dropped_; }   // write() found the queue full
    uint32_t writeErrors() const { return writeErrors_; } // the driver refused

private:
    struct TxItem {
        uint8_t len;
        uint8_t data[kMaxWrite];
    };
    static void rxTask(void* self);
    static void txTask(void* self);

    Config                          config_;
    std::atomic<iTransportRxSink*>  sink_{nullptr};
    QueueHandle_t                   txQueue_ = nullptr;
    TaskHandle_t                    rxTask_ = nullptr;
    TaskHandle_t                    txTask_ = nullptr;
    uint8_t                         rxBuf_[64] = {0};
    TxItem                          txItem_;
    uint32_t                        dropped_ = 0;
    uint32_t                        writeErrors_ = 0;
};
