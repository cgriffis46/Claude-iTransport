// Host test for EspIdfUartTransport behind stand-in ESP-IDF headers
// (test/esp32/sim/): the driver set up as documented (8N1, no TX ring
// buffer), write() never waiting and refusing what doesn't fit, the
// writer and reader passes, and setup failures.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32/sim -I../hw/esp32/inc -I../inc esp32/esp32_uart_test.cpp ../hw/esp32/src/EspIdfUartTransport.cpp -o esp32_uart_test
#include <cstdio>
#include <vector>
#include "EspIdfUartTransport.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

struct Sink : iTransportRxSink {
    std::vector<uint8_t> got;
    void onByteReceived(uint8_t b) override { got.push_back(b); }
};

static void fresh() {
    simRtos().reset();
    simUart().reset();
}

static EspIdfUartTransport::Config cfg() {
    EspIdfUartTransport::Config c;
    c.port = UART_NUM_1;
    c.txPin = 4;
    c.rxPin = 5;
    c.baud = 115200;
    return c;
}

static void testBegin() {
    fresh();
    EspIdfUartTransport u(cfg());
    const uint8_t x = 1;
    CHECK(!u.write(&x, 1));                                 // not begun
    CHECK(u.begin() == ESP_OK);
    const SimUartPort& p = simUart().port[UART_NUM_1];
    CHECK(p.configured && p.config.baud_rate == 115200 && p.config.data_bits == UART_DATA_8_BITS);
    CHECK(p.config.parity == UART_PARITY_DISABLE && p.config.stop_bits == UART_STOP_BITS_1);
    CHECK(p.config.flow_ctrl == UART_HW_FLOWCTRL_DISABLE && p.config.source_clk == UART_SCLK_DEFAULT);
    CHECK(p.tx == 4 && p.rx == 5);
    CHECK(p.installed && p.rxBufferSize == 512 && p.txBufferSize == 0);   // no TX ring buffer
    CHECK(simRtos().tasks.size() == 2 && simRtos().tasks[0].stack == 3072 && simRtos().tasks[1].priority == 10);
    CHECK(simRtos().queues.size() == 1 && simRtos().queues[0]->depth == 4);
}

static void testWrite() {
    fresh();
    EspIdfUartTransport u(cfg());
    u.begin();
    const uint8_t f[5] = {1, 2, 3, 4, 5};
    CHECK(!u.write(f, 0));
    uint8_t big[129] = {0};
    CHECK(!u.write(big, 129) && u.write(big, 128));         // kMaxWrite
    CHECK(u.write(f, 5) && u.write(f, 3) && u.write(f, 1));
    CHECK(!u.write(f, 2) && u.droppedWrites() == 1);        // the queue holds 4
    for (TickType_t w : simRtos().sendWaits) CHECK(w == 0);  // never waits
    // The writer passes, in order.
    CHECK(u.pumpTx(0) && u.pumpTx(0) && u.pumpTx(0) && u.pumpTx(0));
    CHECK(!u.pumpTx(0));                                     // nothing left
    const std::vector<uint8_t>& tx = simUart().port[UART_NUM_1].txData;
    CHECK(tx.size() == 128 + 5 + 3 + 1);
    CHECK(tx[128] == 1 && tx[132] == 5 && tx[133] == 1 && tx[135] == 3 && tx[136] == 1);
    // The caller's buffer can change as soon as write() returns: copied.
    uint8_t g[2] = {7, 8};
    CHECK(u.write(g, 2));
    g[0] = 9;
    u.pumpTx(0);
    CHECK(simUart().port[UART_NUM_1].txData[137] == 7);
    // The driver sending less is counted.
    simUart().port[UART_NUM_1].shortWrite = true;
    u.write(f, 5);
    u.pumpTx(0);
    CHECK(u.writeErrors() == 1);
}

static void testRead() {
    fresh();
    EspIdfUartTransport u(cfg());
    u.begin();
    SimUartPort& p = simUart().port[UART_NUM_1];
    // No sink yet: bytes are taken and dropped, nothing breaks.
    p.rxData = {1, 2};
    CHECK(u.pumpRx(0) == 2);
    Sink s;
    u.setRxSink(s);
    CHECK(u.pumpRx(10) == 0);                                // nothing there: waited, got nothing
    p.rxData = {0xC5, 1, 0xFE, 0, 0};
    p.readWaits.clear();
    CHECK(u.pumpRx(portMAX_DELAY) == 5);
    CHECK(s.got == std::vector<uint8_t>({0xC5, 1, 0xFE, 0, 0}));
    // First byte with the caller's wait, the rest buffered without waiting.
    CHECK(p.readWaits.size() == 2 && p.readWaits[0] == portMAX_DELAY && p.readWaits[1] == 0);
    // More than its buffer: the rest on the next pass, in order.
    s.got.clear();
    for (int i = 0; i < 100; ++i) p.rxData.push_back(static_cast<uint8_t>(i));
    CHECK(u.pumpRx(0) == 64 && u.pumpRx(0) == 36 && u.pumpRx(0) == 0);
    bool inOrder = s.got.size() == 100;
    for (size_t i = 0; inOrder && i < 100; ++i) inOrder = s.got[i] == i;
    CHECK(inOrder);
}

static void testBeginFailures() {
    fresh();
    simUart().port[UART_NUM_2].failParam = ESP_FAIL;
    EspIdfUartTransport::Config c = cfg();
    c.port = UART_NUM_2;
    EspIdfUartTransport a(c);
    CHECK(a.begin() == ESP_FAIL && !simUart().port[UART_NUM_2].installed);
    fresh();
    simUart().port[UART_NUM_2].failInstall = ESP_ERR_INVALID_ARG;
    EspIdfUartTransport b(c);
    CHECK(b.begin() == ESP_ERR_INVALID_ARG && simRtos().tasks.empty());
    fresh();
    simRtos().failTaskCreate = true;
    EspIdfUartTransport d(c);
    CHECK(d.begin() == ESP_ERR_NO_MEM);
    fresh();
    simRtos().failQueueCreate = true;
    EspIdfUartTransport e(c);
    const uint8_t x = 1;
    CHECK(e.begin() == ESP_ERR_NO_MEM && !e.write(&x, 1));
}

int main() {
    testBegin();
    testWrite();
    testRead();
    testBeginFailures();
    fresh();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
