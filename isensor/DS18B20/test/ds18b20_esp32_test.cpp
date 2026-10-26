// ds18b20<EspIdfOneWireTransport>: the DS18B20 driver over the ESP32's
// 1-Wire transport, end to end, behind itransport's stand-in ESP-IDF
// headers (test/esp32/sim: a UART with a simulated 1-Wire line and a DS18B20
// on it, test/esp32/SimOneWireLine.h; SimCmsis.h for CMSIS-RTOS2). The
// transport's worker runs whenever the driver's thread waits for its flag.
// Covers a normal reading (positive and negative), a missing sensor (no
// presence: NAN, then back once it answers), a shorted line, and a lost
// echo character, each recovering.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -I../inc -I../../inc -I$IT/test/esp32 -I$IT/test/esp32/sim -I$IT/hw/esp32/inc -I$IT/hw/freertos/inc -I$IT/inc DS18B20/test/ds18b20_esp32_test.cpp $IT/hw/esp32/src/EspIdfOneWireTransport.cpp $IT/src/OneWireUartTransport.cpp $IT/src/BusTransport.cpp $IT/src/DebugLog.cpp   (IT=iTransport/itransport)
#include <cmath>
#include <cstdio>
#include "EspIdfOneWireTransport.h"
#include "DS18B20.h"
#include "SimCmsis.h"
#include "SimOneWireLine.h"

using namespace DS18B20;

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static int g_mutex;

static EspIdfOneWireBus::Config cfg() {
    EspIdfOneWireBus::Config c;
    c.port = UART_NUM_2;
    c.txPin = 17;
    c.rxPin = 18;
    return c;
}

typedef ds18b20<EspIdfOneWireTransport> Sensor;

// main() once a ms from `from` for `ms` ms; the last reading seen (NAN if
// none) and how many.
struct Run { float last; int readings; uint32_t now; };
static Run run(Sensor& s, uint32_t from, uint32_t ms) {
    Run r{NAN, 0, from};
    for (uint32_t t = 0; t < ms; ++t) {
        r.now = from + t;
        s.main(r.now);
        if (s.newData()) {
            s.getTemp(&r.last);
            ++r.readings;
        }
    }
    return r;
}

int main() {
    simRtos().reset();
    simUart().reset();
    simGpio().reset();
    simCmsis().reset();

    EspIdfOneWireBus wire(cfg());
    CHECK(wire.begin() == ESP_OK);
    Sensor s(&wire, static_cast<osMutexId_t>(&g_mutex));
    SimOneWireLine line;
    line.attach(simUart().port[UART_NUM_2]);
    simCmsis().whileWaiting = [&wire]() { wire.pump(0); };

    float t = 0;
    s.getTemp(&t);
    CHECK(std::isnan(t));                                   // NAN until the first reading

    // A normal run: 25.0625 C, about once a second.
    Run r = run(s, 0, 5000);
    CHECK(r.readings >= 4 && r.readings <= 5);
    CHECK(std::fabs(r.last - 25.0625f) < 1e-4f);
    CHECK(line.conversions >= 4 && line.unknownCommands == 0);

    // Below zero.
    line.ambient = static_cast<int16_t>(-0x0091);          // -9.0625 C
    r = run(s, r.now + 1, 3000);
    CHECK(r.readings >= 2 && std::fabs(r.last - (-9.0625f)) < 1e-4f);

    // Unplugged: no presence, the reading goes to NAN; back when it answers.
    line.present = false;
    r = run(s, r.now + 1, 3000);
    s.getTemp(&t);
    CHECK(std::isnan(t));
    line.present = true;
    line.ambient = 0x0150;                                  // 21.0 C
    r = run(s, r.now + 1, 4000);
    CHECK(r.readings >= 2 && std::fabs(r.last - 21.0f) < 1e-4f);

    // A shorted line, then cleared.
    line.shorted = true;
    r = run(s, r.now + 1, 3000);
    s.getTemp(&t);
    CHECK(std::isnan(t));
    line.shorted = false;
    r = run(s, r.now + 1, 4000);
    CHECK(r.readings >= 2 && std::fabs(r.last - 21.0f) < 1e-4f);

    // One lost echo character: that operation fails, the next cycle reads.
    line.dropEcho = 1;
    r = run(s, r.now + 1, 4000);
    CHECK(r.readings >= 2 && std::fabs(r.last - 21.0f) < 1e-4f);
    CHECK(wire.echoFailures() >= 1);
    CHECK(!simCmsis().held[static_cast<osMutexId_t>(&g_mutex)]);

    simRtos().reset();                                      // the stand-ins' queues
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
