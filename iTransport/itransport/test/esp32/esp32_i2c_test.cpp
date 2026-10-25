// Host test for EspIdfI2CBus and EspIdfI2CTransport behind stand-in
// ESP-IDF headers (test/esp32/sim/: i2c_master over simulated chips, a
// single threaded FreeRTOS, and SimCmsis.h for CMSIS-RTOS2). A transport only queues each
// transfer; the bus's worker (pump(), run here while the issuing thread
// waits for its flag) does it and ends it through
// BusTransport::onTransferComplete(). Covers the bus set up as documented,
// each kind of transfer, NACKs and driver errors, two devices sharing a
// bus and its mutex, the device table (one handle an address, full),
// a refused submit, checkDevice()'s probe, and the blocking helpers.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32/sim -I../hw/esp32/inc -I../hw/freertos/inc -I../inc esp32/esp32_i2c_test.cpp ../hw/esp32/src/EspIdfI2CTransport.cpp ../src/I2CTransport.cpp ../src/BusTransport.cpp ../src/DebugLog.cpp -o esp32_i2c_test
#include <cstdio>
#include <vector>
#include "EspIdfI2CTransport.h"
#include "SimCmsis.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static int g_mutex;                                   // stands in for an osMutexNew() result
static osMutexId_t mutex() { return &g_mutex; }

static void fresh() {
    simRtos().reset();
    simMutexes().reset();
    simI2c().reset();
    simCmsis().reset();
}

static EspIdfI2CBus::Config cfg() {
    EspIdfI2CBus::Config c;
    c.port = I2C_NUM_0;
    c.sdaPin = 8;
    c.sclPin = 9;
    return c;
}

// The worker runs whenever a thread waits for its transfer.
static void workerRunsWhileWaiting(EspIdfI2CBus& bus) {
    simCmsis().whileWaiting = [&bus]() { bus.pump(0); };
}

// Waits as a driver does: isBusy() until it lands.
static bool land(ISensorTransport& t) {
    for (int i = 0; i < 10 && t.isBusy(); ++i) {}
    return !t.isBusy();
}

static void testBegin() {
    fresh();
    EspIdfI2CBus::Config c = cfg();
    c.internalPullups = true;
    EspIdfI2CBus bus(c);
    CHECK(bus.probe(0x44, 10) == ESP_ERR_INVALID_STATE);   // not begun
    CHECK(bus.begin() == ESP_OK);
    const i2c_master_bus_config_t& b = simI2c().busCfg;
    CHECK(simI2c().busMade && b.i2c_port == I2C_NUM_0 && b.sda_io_num == 8 && b.scl_io_num == 9);
    CHECK(b.clk_source == I2C_CLK_SRC_DEFAULT && b.glitch_ignore_cnt == 7);
    CHECK(b.trans_queue_depth == 0);                       // synchronous transfers
    CHECK(b.flags.enable_internal_pullup == 1);
    CHECK(simRtos().tasks.size() == 1 && simRtos().tasks[0].name == "i2c_worker");
    CHECK(simRtos().tasks[0].stack == 3072 && simRtos().tasks[0].priority == 10);
    CHECK(simRtos().queues.size() == 1 && simRtos().queues[0]->depth == 1);
    CHECK(bus.handle() != nullptr);

    // Failures pass through.
    fresh();
    simI2c().failNewBus = ESP_ERR_INVALID_ARG;
    EspIdfI2CBus bad(cfg());
    CHECK(bad.begin() == ESP_ERR_INVALID_ARG && simRtos().tasks.empty());
    fresh();
    simRtos().failTaskCreate = true;
    EspIdfI2CBus noTask(cfg());
    CHECK(noTask.begin() == ESP_ERR_NO_MEM);
    EspIdfI2CTransport t(&noTask, 0x44, mutex());
    uint8_t r[1];
    CHECK(!t.readRegs(0x00, r, 1));                        // no worker: refused at once
    CHECK(!simCmsis().held[mutex()]);                      // and the bus given back
}

static void testTransfers() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    workerRunsWhileWaiting(bus);
    SimI2cChip& chip = simI2c().chips[0x77];
    chip.reg[0xD0] = 0x61;
    chip.reg[0xD1] = 0x22;
    EspIdfI2CTransport t(&bus, 0x77, mutex());

    // A register read: the register, a repeated start, the bytes.
    uint8_t id[2] = {0, 0};
    CHECK(t.readRegs(0xD0, id, 2));
    CHECK(simCmsis().held[mutex()]);                       // issued: the bus held while in flight
    CHECK(simRtos().queues[0]->items.size() == 1);         // and the job queued for the worker
    CHECK(land(t) && !t.lastOpFailed());
    CHECK(id[0] == 0x61 && id[1] == 0x22);
    CHECK(chip.writes.size() == 1 && chip.writes[0] == std::vector<uint8_t>({0xD0}));
    CHECK(!simCmsis().held[mutex()]);                      // given back when it landed
    CHECK(simI2c().lastTimeout == 50);                     // xferTimeoutMs

    // A register write: the register and the data in one write.
    const uint8_t w[3] = {0xA1, 0xA2, 0xA3};
    CHECK(t.writeRegs(0x72, w, 3) && land(t) && !t.lastOpFailed());
    CHECK(chip.writes.back() == std::vector<uint8_t>({0x72, 0xA1, 0xA2, 0xA3}));
    CHECK(chip.reg[0x72] == 0xA1 && chip.reg[0x74] == 0xA3);
    CHECK(t.writeReg(0x74, 0x55) && land(t) && chip.reg[0x74] == 0x55);

    // The longest write: the register and kMaxWriteLen bytes.
    uint8_t big[ISensorTransport::kMaxWriteLen];
    for (size_t i = 0; i < sizeof big; ++i) big[i] = static_cast<uint8_t>(i + 1);
    CHECK(t.writeRegs(0x20, big, sizeof big) && land(t) && !t.lastOpFailed());
    CHECK(chip.writes.back().size() == 1 + sizeof big && chip.reg[0x20 + 31] == 32);

    // Command style: the bytes alone, each way.
    const uint8_t cmd[2] = {0x24, 0x00};
    CHECK(t.writeBytes(cmd, 2) && land(t));
    CHECK(chip.writes.back() == std::vector<uint8_t>({0x24, 0x00}));
    chip.ptr = 0xD0;
    uint8_t got[2] = {0, 0};
    CHECK(t.readBytes(got, 2) && land(t) && got[0] == 0x61 && got[1] == 0x22);
    CHECK(bus.failures() == 0);

    // The caller's write buffer may change as soon as the call returns.
    uint8_t v = 0x11;
    CHECK(t.writeRegs(0x30, &v, 1));
    v = 0x99;
    CHECK(land(t) && chip.reg[0x30] == 0x11);
}

static void testFailures() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    workerRunsWhileWaiting(bus);
    simI2c().chips[0x44];
    EspIdfI2CTransport absent(&bus, 0x45, mutex());
    EspIdfI2CTransport there(&bus, 0x44, mutex());
    uint8_t r[2];
    CHECK(absent.readRegs(0x00, r, 2) && land(absent) && absent.lastOpFailed());   // NACK
    CHECK(bus.failures() == 1 && bus.lastError() == ESP_ERR_INVALID_STATE);
    CHECK(!simCmsis().held[mutex()]);
    // A transfer ESP-IDF ends by its timeout fails the same way.
    simI2c().failNext = ESP_ERR_TIMEOUT;
    CHECK(there.readBytes(r, 2) && land(there) && there.lastOpFailed());
    CHECK(bus.failures() == 2 && bus.lastError() == ESP_ERR_TIMEOUT);
    // And the next one is fine.
    CHECK(there.readBytes(r, 2) && land(there) && !there.lastOpFailed());
    CHECK(bus.failures() == 2);
}

static void testSharedBus() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    simI2c().chips[0x44].reg[0] = 0x44;
    simI2c().chips[0x76].reg[0] = 0x76;
    EspIdfI2CTransport a(&bus, 0x44, mutex());
    EspIdfI2CTransport b(&bus, 0x76, mutex());
    uint8_t ra = 0, rb = 0;
    CHECK(a.readRegs(0x00, &ra, 1));
    CHECK(!b.readRegs(0x00, &rb, 1));                      // a holds the bus
    CHECK(bus.pump(0));                                    // the worker does a's
    CHECK(!bus.pump(0));                                   // and nothing else is queued
    CHECK(!a.isBusy() && ra == 0x44);
    CHECK(b.readRegs(0x00, &rb, 1) && bus.pump(0) && !b.isBusy() && rb == 0x76);
    // One device handle an address, made once and kept.
    for (int i = 0; i < 3; ++i) {
        CHECK(a.readRegs(0x00, &ra, 1) && bus.pump(0) && !a.isBusy());
    }
    CHECK(simI2c().devs.size() == 2);
    CHECK(simI2c().devs[0]->cfg.device_address == 0x44 && simI2c().devs[0]->cfg.scl_speed_hz == 100000);
    CHECK(simI2c().devs[0]->cfg.dev_addr_length == I2C_ADDR_BIT_LEN_7);
    // The device table's lock is always given back.
    for (SimMutex* m : simMutexes().all) CHECK(!m->held && m->takes == m->gives);
}

static void testDeviceTable() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    uint8_t r = 0;
    for (uint8_t a = 0x10; a < 0x10 + EspIdfI2CBus::kMaxDevices; ++a) {
        simI2c().chips[a];
        CHECK(bus.readRegs(a, 0, &r, 1, 10) == ESP_OK);
    }
    CHECK(simI2c().devs.size() == EspIdfI2CBus::kMaxDevices);
    // Full: a new address is refused, the known ones still work.
    simI2c().chips[0x60];
    CHECK(bus.readRegs(0x60, 0, &r, 1, 10) == ESP_ERR_NO_MEM);
    EspIdfI2CTransport t(&bus, 0x60, mutex());
    CHECK(t.readRegs(0x00, &r, 1) && bus.pump(0) && !t.isBusy() && t.lastOpFailed());
    CHECK(bus.lastError() == ESP_ERR_NO_MEM);
    CHECK(bus.readRegs(0x10, 0, &r, 1, 10) == ESP_OK);
    // ESP-IDF refusing a device: the same.
    fresh();
    EspIdfI2CBus bus2(cfg());
    bus2.begin();
    simI2c().chips[0x44];
    simI2c().failAddDevice = true;
    CHECK(bus2.write(0x44, &r, 1, 10) == ESP_ERR_NO_MEM);
    simI2c().failAddDevice = false;
    CHECK(bus2.write(0x44, &r, 1, 10) == ESP_OK);          // tried again next time
}

static void testSubmitRefused() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    simI2c().chips[0x44];
    // Something already queued (can't happen while every user takes the
    // bus mutex): the transport's call is refused and the bus given back.
    EspIdfI2CBus::Job j{EspIdfI2CBus::Op::Receive, 0x44, 0, nullptr, 0};
    uint8_t r[1];
    j.data = r;
    j.len = 1;
    CHECK(bus.submit(j));
    EspIdfI2CTransport t(&bus, 0x44, mutex());
    CHECK(!t.readRegs(0x00, r, 1) && !t.isBusy());
    CHECK(!simCmsis().held[mutex()]);
    CHECK(simRtos().sendWaits.back() == 0);                // never waits
}

static void testCheckDeviceAndHelpers() {
    fresh();
    EspIdfI2CBus bus(cfg());
    bus.begin();
    simI2c().chips[0x38].reg[0x71] = 0x18;
    EspIdfI2CTransport t(&bus, 0x38, mutex());
    EspIdfI2CTransport none(&bus, 0x39, mutex());
    CHECK(t.checkDevice() && !t.lastOpFailed());
    CHECK(simI2c().probes == 1 && simI2c().lastProbeTimeout == 10);
    CHECK(!none.checkDevice() && none.lastOpFailed());
    CHECK(simI2c().probes == 3);                           // two trials
    CHECK(!simCmsis().held[mutex()]);
    // checkDevice() waits its turn for the bus.
    simCmsis().held[mutex()] = true;
    CHECK(!t.checkDevice() && simI2c().probes == 3);
    simCmsis().held[mutex()] = false;

    // The blocking helpers, for a scan.
    CHECK(bus.probe(0x38, 2) == ESP_OK && bus.probe(0x50, 2) == ESP_ERR_NOT_FOUND);
    uint8_t s = 0;
    CHECK(bus.readRegs(0x38, 0x71, &s, 1, 10) == ESP_OK && s == 0x18);
    const uint8_t cmd[3] = {0xAC, 0x33, 0x00};
    CHECK(bus.write(0x38, cmd, 3, 10) == ESP_OK);
    CHECK(simI2c().chips[0x38].writes.back() == std::vector<uint8_t>({0xAC, 0x33, 0x00}));
    simI2c().chips[0x38].ptr = 0x71;
    CHECK(bus.read(0x38, &s, 1, 10) == ESP_OK && s == 0x18);
    CHECK(bus.read(0x50, &s, 1, 10) == ESP_ERR_INVALID_STATE);
    CHECK(bus.reset() == ESP_OK && simI2c().resets == 1);
    CHECK(bus.failures() == 0);                            // the helpers aren't counted
}

int main() {
    testBegin();
    testTransfers();
    testFailures();
    testSharedBus();
    testDeviceTable();
    testSubmitRefused();
    testCheckDeviceAndHelpers();
    fresh();                                              // the stand-ins' records freed
    std::printf("esp32_i2c_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
