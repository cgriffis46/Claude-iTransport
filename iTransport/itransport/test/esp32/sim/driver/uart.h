#pragma once
// Stand-in for ESP-IDF's driver/uart.h (v5.3.2): the names
// EspIdfUartTransport uses, over a simulated UART per port.
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

typedef enum { UART_NUM_0, UART_NUM_1, UART_NUM_2, UART_NUM_MAX } uart_port_t;
typedef enum { UART_DATA_5_BITS, UART_DATA_6_BITS, UART_DATA_7_BITS, UART_DATA_8_BITS } uart_word_length_t;
typedef enum { UART_PARITY_DISABLE = 0, UART_PARITY_EVEN = 2, UART_PARITY_ODD = 3 } uart_parity_t;
typedef enum { UART_STOP_BITS_1 = 1, UART_STOP_BITS_1_5 = 2, UART_STOP_BITS_2 = 3 } uart_stop_bits_t;
typedef enum { UART_HW_FLOWCTRL_DISABLE = 0, UART_HW_FLOWCTRL_RTS = 1 } uart_hw_flowcontrol_t;
typedef enum { UART_SCLK_DEFAULT = 1 } uart_sclk_t;
#define UART_PIN_NO_CHANGE (-1)

typedef struct {
    int                   baud_rate;
    uart_word_length_t    data_bits;
    uart_parity_t         parity;
    uart_stop_bits_t      stop_bits;
    uart_hw_flowcontrol_t flow_ctrl;
    uint8_t               rx_flow_ctrl_thresh;
    uart_sclk_t           source_clk;
} uart_config_t;

struct SimUartPort {
    bool          configured = false;
    uart_config_t config{};
    int           tx = -2, rx = -2;
    bool          installed = false;
    int           rxBufferSize = 0, txBufferSize = -1;
    std::deque<uint8_t> rxData;
    std::vector<uint8_t> txData;
    std::vector<TickType_t> readWaits;
    esp_err_t     failParam = ESP_OK, failPin = ESP_OK, failInstall = ESP_OK;
    bool          shortWrite = false;      // uart_write_bytes sends one byte less
};
struct SimUart { SimUartPort port[UART_NUM_MAX]; void reset() { *this = SimUart(); } };
inline SimUart& simUart() { static SimUart s; return s; }

inline esp_err_t uart_param_config(uart_port_t p, const uart_config_t* c) {
    SimUartPort& u = simUart().port[p];
    if (u.failParam != ESP_OK) return u.failParam;
    u.config = *c;
    u.configured = true;
    return ESP_OK;
}
inline esp_err_t uart_set_pin(uart_port_t p, int tx, int rx, int, int) {
    SimUartPort& u = simUart().port[p];
    if (u.failPin != ESP_OK) return u.failPin;
    u.tx = tx; u.rx = rx;
    return ESP_OK;
}
inline esp_err_t uart_driver_install(uart_port_t p, int rxSize, int txSize, int, QueueHandle_t*, int) {
    SimUartPort& u = simUart().port[p];
    if (u.failInstall != ESP_OK) return u.failInstall;
    u.installed = true;
    u.rxBufferSize = rxSize;
    u.txBufferSize = txSize;
    return ESP_OK;
}
inline int uart_read_bytes(uart_port_t p, void* buf, uint32_t len, TickType_t wait) {
    SimUartPort& u = simUart().port[p];
    u.readWaits.push_back(wait);
    uint32_t n = 0;
    uint8_t* b = static_cast<uint8_t*>(buf);
    while (n < len && !u.rxData.empty()) { b[n++] = u.rxData.front(); u.rxData.pop_front(); }
    return static_cast<int>(n);
}
inline esp_err_t uart_get_buffered_data_len(uart_port_t p, size_t* size) {
    *size = simUart().port[p].rxData.size();
    return ESP_OK;
}
inline int uart_write_bytes(uart_port_t p, const void* src, size_t size) {
    SimUartPort& u = simUart().port[p];
    const uint8_t* s = static_cast<const uint8_t*>(src);
    const size_t n = u.shortWrite && size ? size - 1 : size;
    u.txData.insert(u.txData.end(), s, s + n);
    return static_cast<int>(n);
}
