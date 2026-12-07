// Host test for EspIdfOneWireBus and EspIdfOneWireTransport behind stand-in ESP-IDF headers
// (test/esp32/sim/: a UART per port with a simulated 1-Wire line hooked
// on, a single threaded FreeRTOS, and SimCmsis.h for CMSIS-RTOS2). An
// operation only queues the slots; the worker (pump(), run here while the
// issuing thread waits for its flag) sends them, reads the echo and reports
// it. Covers set-up (TX open drain before uart_set_pin, 9600 8N1, no TX
// ring), reset with and without presence, a shorted line, writes heard back
// as sent and not, reads, baud changes only when needed, a short echo
// (onUartError, input flushed), refusals before begin() and while busy,
// and the bus mutex released after each operation.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32 -Iesp32/sim -I../hw/esp32/inc -I../hw/freertos/inc -I../inc esp32/esp32_onewire_test.cpp ../hw/esp32/src/EspIdfOneWireTransport.cpp ../src/OneWireUartTransport.cpp ../src/BusTransport.cpp ../src/DebugLog.cpp -o esp32_onewire_test
#include <cstdio>
#include <vector>
#include "EspIdfOneWireTransport.h"
#include "SimCmsis.h"
#include "SimOneWireLine.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static int g_mutex;                                   // stands in for an osMutexNew() result
static osMutexId_t mutex() { return &g_mutex; }

static void fresh() {
    simRtos().reset();
    simUart().reset();
    simGpio().reset();
    simCmsis().reset();
}

static EspIdfOneWireBus::Config cfg() {
    EspIdfOneWireBus::Config c;
    c.port = UART_NUM_2;
    c.txPin = 17;
    c.rxPin = 18;
    return c;
}

static void workerRunsWhileWaiting(EspIdfOneWireBus& bus) {
    simCmsis().whileWaiting = [&bus]() { bus.pump(0); };
}

// Waits (bounded) for the operation to land; false if it never does.
static bool land(EspIdfOneWireTransport& t) {
    for (int i = 0; i < 4; ++i) if (!t.isBusy()) return true;
    return false;
}

static void testBegin() {
    fresh();
    EspIdfOneWireBus tbus(cfg());
    EspIdfOneWireTransport t(&tbus, mutex());
    CHECK(!t.reset());                                      // refused before begin()
    CHECK(!simCmsis().held[mutex()]);                       // and the bus given back
    // The worker (priority 10) may run before xTaskCreate() returns: it must
    // find its queue there, or pump() returns at once and it spins.
    bool startedWhenWorkerRan = false;
    simRtos().onTaskCreate = [&](void* param) {
        startedWhenWorkerRan = param == &tbus && tbus.started();
    };
    CHECK(tbus.begin() == ESP_OK);
    simRtos().onTaskCreate = nullptr;
    CHECK(startedWhenWorkerRan);
    CHECK(tbus.begin() == ESP_ERR_INVALID_STATE);
    const SimUartPort& p = simUart().port[UART_NUM_2];
    CHECK(simGpio().directions.size() == 1 && simGpio().directions[0].pin == 17 &&
          simGpio().directions[0].mode == GPIO_MODE_OUTPUT_OD);
    CHECK(p.txOpenDrainAtSetPin);                           // open drain first, then the UART's routing
    CHECK(p.tx == 17 && p.rx == 18);
    CHECK(p.configured && p.config.baud_rate == 9600 && p.config.data_bits == UART_DATA_8_BITS);
    CHECK(p.config.parity == UART_PARITY_DISABLE && p.config.stop_bits == UART_STOP_BITS_1);
    CHECK(p.installed && p.rxBufferSize == 256 && p.txBufferSize == 0);
    CHECK(simRtos().tasks.size() == 1 && simRtos().tasks[0].stack == 3072 && simRtos().tasks[0].priority == 10);
    CHECK(simRtos().queues.size() == 1 && simRtos().queues[0]->depth == 1);
}

static void testReset() {
    fresh();
    EspIdfOneWireBus tbus(cfg());
    EspIdfOneWireTransport t(&tbus, mutex());
    tbus.begin();
    SimOneWireLine line;
    line.attach(simUart().port[UART_NUM_2]);
    workerRunsWhileWaiting(tbus);

    CHECK(t.reset());
    for (TickType_t w : simRtos().sendWaits) CHECK(w == 0);    // never waits on the queue
    CHECK(land(t) && !t.lastOpFailed() && t.presence());
    CHECK(line.resets == 1);
    // The transport doesn't trust what begin() set: the first operation
    // sets its rate (OneWireUartTransport's baud_ starts unknown).
    CHECK(simUart().port[UART_NUM_2].bauds == std::vector<int>({9600}));
    CHECK(t.reset() && land(t));
    CHECK(simUart().port[UART_NUM_2].bauds.size() == 1);   // then only when it changes
    CHECK(!simCmsis().held[mutex()]);

    line.present = false;
    CHECK(t.reset() && land(t) && !t.lastOpFailed() && !t.presence());

    line.shorted = true;                                    // line held low: a fault
    CHECK(t.reset() && land(t) && t.lastOpFailed());
    line.shorted = false;
    line.present = true;
    CHECK(t.reset() && land(t) && !t.lastOpFailed() && t.presence());
}

static void testWriteRead() {
    fresh();
    EspIdfOneWireBus tbus(cfg());
    EspIdfOneWireTransport t(&tbus, mutex());
    tbus.begin();
    SimOneWireLine line;
    line.ambient = static_cast<int16_t>(-0x0091);          // -9.0625 C
    SimUartPort& p = simUart().port[UART_NUM_2];
    line.attach(p);
    workerRunsWhileWaiting(tbus);

    CHECK(t.reset() && land(t) && t.presence());
    const uint8_t convert[2] = {0xCC, 0x44};
    CHECK(t.writeBytes(convert, 2) && land(t) && !t.lastOpFailed());
    CHECK(p.bauds == std::vector<int>({9600, 115200}));    // to the slot rate once
    CHECK(line.conversions == 1 && line.unknownCommands == 0);
    CHECK(p.txData.size() == 1 + 16);                       // the reset character, then 16 slots

    CHECK(t.reset() && land(t) && t.presence());
    CHECK(p.bauds == std::vector<int>({9600, 115200, 9600}));
    const uint8_t readPad[2] = {0xCC, 0xBE};
    CHECK(t.writeBytes(readPad, 2) && land(t) && !t.lastOpFailed());
    uint8_t pad[9] = {0};
    CHECK(t.readBytes(pad, 9) && land(t) && !t.lastOpFailed());
    CHECK(p.bauds.size() == 4);                             // no change between write and read
    const int16_t raw = static_cast<int16_t>(pad[0] | (pad[1] << 8));
    CHECK(raw == -0x0091 && pad[4] == 0x7F);
    CHECK(SimOneWireLine::crc8(pad, 8) == pad[8]);
    CHECK(!simCmsis().held[mutex()]);
}

static void testFaults() {
    fresh();
    EspIdfOneWireBus tbus(cfg());
    EspIdfOneWireTransport t(&tbus, mutex());
    tbus.begin();
    SimOneWireLine line;
    SimUartPort& p = simUart().port[UART_NUM_2];
    line.attach(p);
    workerRunsWhileWaiting(tbus);

    // A slot lost on the way back: the worker reports an error, the
    // transport fails the operation and flushes the input.
    CHECK(t.reset() && land(t));
    line.dropEcho = 1;
    const int flushesBefore = p.flushes;
    const uint8_t b = 0xCC;
    CHECK(t.writeBytes(&b, 1) && land(t) && t.lastOpFailed());
    CHECK(tbus.echoFailures() == 1);
    CHECK(p.flushes >= flushesBefore + 2);                  // before the send, and halAbort()
    CHECK(!simCmsis().held[mutex()]);

    // A write the line doesn't carry as sent (shorted mid-way) fails.
    line.shorted = true;
    CHECK(t.writeBytes(&b, 1) && land(t) && t.lastOpFailed());
    line.shorted = false;

    // The baud rate can't be changed: refused at once, bus given back.
    CHECK(t.reset() && land(t));                            // now at 9600
    p.failBaud = ESP_FAIL;
    CHECK(!t.writeBytes(&b, 1));
    CHECK(!simCmsis().held[mutex()]);
    p.failBaud = ESP_OK;
    CHECK(t.writeBytes(&b, 1) && land(t) && !t.lastOpFailed());   // and recovers

    // Busy: a second operation while one is in flight is refused.
    simCmsis().whileWaiting = nullptr;
    CHECK(t.reset());
    CHECK(t.isBusy());
    CHECK(!t.reset());
    CHECK(tbus.pump(0) && !t.isBusy());

    // Bad lengths never reach the worker.
    uint8_t big[iTransportOneWire::kMaxLen + 1] = {0};
    CHECK(!t.writeBytes(big, sizeof big) && !t.readBytes(big, 0));
}

static void testBeginFailures() {
    fresh();
    simGpio().failDirection = ESP_ERR_INVALID_ARG;
    EspIdfOneWireBus abus(cfg());
    EspIdfOneWireTransport a(&abus, mutex());
    CHECK(abus.begin() == ESP_ERR_INVALID_ARG && !simUart().port[UART_NUM_2].configured);
    fresh();
    simUart().port[UART_NUM_2].failInstall = ESP_FAIL;
    EspIdfOneWireBus bbus(cfg());
    EspIdfOneWireTransport b(&bbus, mutex());
    CHECK(bbus.begin() == ESP_FAIL && simRtos().tasks.empty());
    CHECK(!b.reset());
    fresh();
    simRtos().failTaskCreate = true;
    EspIdfOneWireBus cbus(cfg());
    EspIdfOneWireTransport c(&cbus, mutex());
    CHECK(cbus.begin() == ESP_ERR_NO_MEM && !c.reset());
    CHECK(!cbus.started() && simRtos().queues.empty());     // the queue given back
}

int main() {
    testBegin();
    testReset();
    testWriteRead();
    testFaults();
    testBeginFailures();
    fresh();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
