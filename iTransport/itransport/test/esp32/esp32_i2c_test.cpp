// Host test for EspIdfI2CBus and EspIdfI2CTransport behind stand-in
// ESP-IDF headers (test/esp32/sim/): the bus made synchronous so errors
// are reported, transfers handed to the worker without waiting, NACKs
// and timeouts landing as failures, the bus mutex keeping two devices
// apart, the wake-up on notification slot 1 (slot 0 untouched), and
// checkDevice() through i2c_master_probe().
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32/sim -I../hw/esp32/inc -I../inc esp32/esp32_i2c_test.cpp ../hw/esp32/src/EspIdfI2CBus.cpp ../hw/esp32/src/EspIdfI2CTransport.cpp ../src/I2CTransport.cpp ../src/BusTransport.cpp ../src/DebugLog.cpp -o esp32_i2c_test
#include <cstdio>
#include "EspIdfI2CTransport.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void fresh() {
    simRtos().reset();
    simI2c().reset();
}

static EspIdfI2CBus::Config busCfg() {
    EspIdfI2CBus::Config c;
    c.port = 0;
    c.sdaPin = 8;
    c.sclPin = 9;
    c.xferTimeoutMs = 25;
    return c;
}

// Lets the transfer land: the worker runs it, then the caller looks.
static bool land(EspIdfI2CBus& bus, EspIdfI2CTransport& t) {
    if (!t.isBusy()) return false;          // must still be in flight before the worker runs
    if (!bus.pump(0)) return false;
    return !t.isBusy();
}

static void testBegin() {
    fresh();
    EspIdfI2CBus::Config c = busCfg();
    c.internalPullups = true;
    EspIdfI2CBus bus(c);
    CHECK(bus.mutex() != nullptr);                          // made in the constructor
    EspIdfI2CTransport t(bus, 0x6D, 400000);
    CHECK(t.begin() == ESP_ERR_INVALID_STATE);              // the bus isn't begun
    uint8_t b[2] = {0};
    CHECK(!t.readRegs(0x06, b, 2));                         // refused until begun
    CHECK(bus.begin() == ESP_OK);
    CHECK(bus.begin() == ESP_ERR_INVALID_STATE);            // once
    const i2c_master_bus_config_t& bc = simI2c().buses.at(0)->config;
    CHECK(bc.i2c_port == 0 && bc.sda_io_num == 8 && bc.scl_io_num == 9);
    CHECK(bc.clk_source == I2C_CLK_SRC_DEFAULT && bc.glitch_ignore_cnt == 7);
    CHECK(bc.trans_queue_depth == 0);                       // synchronous: errors reported
    CHECK(bc.flags.enable_internal_pullup == 1);
    CHECK(simRtos().queues.size() == 1 && simRtos().queues[0]->depth == 1);
    CHECK(simRtos().tasks.size() == 1 && simRtos().tasks[0].stack == 3072 && simRtos().tasks[0].priority == 10);
    CHECK(t.begin() == ESP_OK && t.begin() == ESP_ERR_INVALID_STATE);
    const i2c_device_config_t& dc = simI2c().devs.at(0)->config;
    CHECK(dc.dev_addr_length == I2C_ADDR_BIT_LEN_7 && dc.device_address == 0x6D && dc.scl_speed_hz == 400000);
}

static void testWriteRead() {
    fresh();
    EspIdfI2CBus bus(busCfg());
    bus.begin();
    EspIdfI2CTransport t(bus, 0x6D);
    t.begin();
    SimI2cDevice& chip = simI2c().chips[0x6D];

    const uint8_t w[3] = {0x11, 0x22, 0x33};
    CHECK(t.writeRegs(0x30, w, 3));
    for (TickType_t s : simRtos().sendWaits) CHECK(s == 0);     // never waits on the queue
    CHECK(chip.writes.empty());                                 // nothing on the bus until the worker runs
    CHECK(land(bus, t) && !t.lastOpFailed());
    CHECK(chip.writes.size() == 1 && chip.writes[0] == std::vector<uint8_t>({0x30, 0x11, 0x22, 0x33}));
    CHECK(chip.regs[0x30] == 0x11 && chip.regs[0x32] == 0x33);
    CHECK(simI2c().timeoutsMs.back() == 25);                    // the bus's transfer timeout

    chip.regs[0x06] = 0xAB; chip.regs[0x07] = 0xCD; chip.regs[0x08] = 0xEF;
    uint8_t r[3] = {0};
    CHECK(t.readRegs(0x06, r, 3));
    CHECK(land(bus, t) && !t.lastOpFailed());
    CHECK(r[0] == 0xAB && r[1] == 0xCD && r[2] == 0xEF);
    CHECK(chip.writes.back() == std::vector<uint8_t>({0x06}));  // register, repeated start, read

    // Command-style: bytes alone.
    const uint8_t cmd[2] = {0x24, 0x00};
    CHECK(t.writeBytes(cmd, 2) && land(bus, t));
    CHECK(chip.writes.back() == std::vector<uint8_t>({0x24, 0x00}));
    uint8_t two[2] = {0};
    chip.ptr = 0x24; chip.regs[0x24] = 7; chip.regs[0x25] = 9;
    CHECK(t.readBytes(two, 2) && land(bus, t) && two[0] == 7 && two[1] == 9);

    // The caller's write buffer may change as soon as writeRegs() returns.
    uint8_t v = 0x5A;
    CHECK(t.writeRegs(0x40, &v, 1));
    v = 0;
    CHECK(land(bus, t) && chip.regs[0x40] == 0x5A);
    CHECK(bus.transfers() == 5 && bus.failures() == 0);
}

static void testFailures() {
    fresh();
    EspIdfI2CBus bus(busCfg());
    bus.begin();
    EspIdfI2CTransport absent(bus, 0x50);
    absent.begin();
    uint8_t r[2] = {0};
    // Nobody at 0x50: the NACK comes back as a failed transfer (the
    // asynchronous driver would never have called back).
    CHECK(absent.readRegs(0x00, r, 2));
    CHECK(land(bus, absent) && absent.lastOpFailed());
    CHECK(bus.failures() == 1 && bus.lastError() == ESP_FAIL);

    // A clock held low: the driver's timeout, reported, then normal again.
    EspIdfI2CTransport t(bus, 0x6D);
    t.begin();
    simI2c().chips[0x6D].timeouts = 1;
    CHECK(t.readRegs(0x00, r, 2) && land(bus, t) && t.lastOpFailed());
    CHECK(bus.lastError() == ESP_ERR_TIMEOUT);
    CHECK(t.readRegs(0x00, r, 2) && land(bus, t) && !t.lastOpFailed());

    // A write too long for the transport is refused before the bus.
    uint8_t big[ISensorTransport::kMaxWriteLen + 1] = {0};
    CHECK(!t.writeRegs(0x00, big, sizeof big));
    CHECK(!simRtos().mutexWaits.empty());
}

static void testTwoDevices() {
    fresh();
    EspIdfI2CBus bus(busCfg());
    bus.begin();
    EspIdfI2CTransport a(bus, 0x6D), b(bus, 0x76);
    a.begin(); b.begin();
    simI2c().chips[0x6D];
    simI2c().chips[0x76].regs[0xD0] = 0x60;
    uint8_t ra[1] = {0}, rb[1] = {0};
    CHECK(a.readRegs(0x00, ra, 1));
    // b, from another task, can't start while a holds the bus.
    simRtos().current = &simRtos().otherTask;
    CHECK(!b.readRegs(0xD0, rb, 1));
    CHECK(simRtos().mutexWaits.back() == 100);              // BusTransport::kMutexTimeoutTicks
    simRtos().current = &simRtos().mainTask;
    CHECK(land(bus, a));                                    // a lands: the bus is released
    simRtos().current = &simRtos().otherTask;
    CHECK(b.readRegs(0xD0, rb, 1));
    CHECK(b.isBusy() && bus.pump(0) && !b.isBusy() && rb[0] == 0x60);
    // The worker woke the task that issued each transfer, on slot 1 only.
    CHECK(simRtos().otherTask.value[0] == 0 && simRtos().mainTask.value[0] == 0);
    simRtos().current = &simRtos().mainTask;
    bool slot1 = !simRtos().notifyTakes.empty();
    for (const auto& n : simRtos().notifyTakes) slot1 = slot1 && n.index == 1 && n.wait == 50;
    CHECK(slot1);
}

static void testWakeAndOtherBits() {
    fresh();
    EspIdfI2CBus bus(busCfg());
    bus.begin();
    EspIdfI2CTransport t(bus, 0x6D);
    t.begin();
    simI2c().chips[0x6D];
    simRtos().mainTask.value[0] = 3;                        // the application's own events
    uint8_t r[1] = {0};
    CHECK(t.readRegs(0x00, r, 1));
    CHECK(t.isBusy());                                      // waited on slot 1, nothing yet
    CHECK(bus.pump(0));
    CHECK(simRtos().mainTask.value[1] == 1);                // the worker's give
    // The completion is read before waiting, so the give stays behind.
    CHECK(!t.isBusy() && simRtos().mainTask.value[1] == 1);
    CHECK(simRtos().mainTask.value[0] == 3);                // slot 0 left alone
    // That leftover give only means "look again": the next transfer is
    // still busy until it really lands, and the give is used up.
    CHECK(t.readRegs(0x00, r, 1));
    CHECK(t.isBusy() && simRtos().mainTask.value[1] == 0);
    CHECK(bus.pump(0) && !t.isBusy());
    CHECK(simRtos().mainTask.value[0] == 3);
}

static void testCheckDevice() {
    fresh();
    EspIdfI2CBus bus(busCfg());
    EspIdfI2CTransport t(bus, 0x6D);
    CHECK(!t.checkDevice());                                // no bus yet
    bus.begin();
    t.begin();
    CHECK(!t.checkDevice() && t.lastOpFailed());            // nobody there
    CHECK(simI2c().probes == 2);                            // two tries
    simI2c().chips[0x6D];
    CHECK(t.checkDevice() && !t.lastOpFailed());
    CHECK(simI2c().timeoutsMs.back() == 25);
    CHECK(!bus.mutex()->taken);                             // released
}

static void testBeginFailures() {
    fresh();
    simI2c().failNewBus = ESP_ERR_INVALID_ARG;
    EspIdfI2CBus a(busCfg());
    CHECK(a.begin() == ESP_ERR_INVALID_ARG && a.handle() == nullptr && simRtos().tasks.empty());
    fresh();
    simRtos().failTaskCreate = true;
    EspIdfI2CBus b(busCfg());
    CHECK(b.begin() == ESP_ERR_NO_MEM);
    fresh();
    EspIdfI2CBus c(busCfg());
    c.begin();
    simI2c().failAddDevice = ESP_ERR_NO_MEM;
    EspIdfI2CTransport t(c, 0x6D);
    uint8_t r[1];
    CHECK(t.begin() == ESP_ERR_NO_MEM && !t.readRegs(0, r, 1));
    CHECK(!c.mutex()->taken);                               // a refused transfer gives the bus back
}

int main() {
    testBegin();
    testWriteRead();
    testFailures();
    testTwoDevices();
    testWakeAndOtherBits();
    testCheckDevice();
    testBeginFailures();
    fresh();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
