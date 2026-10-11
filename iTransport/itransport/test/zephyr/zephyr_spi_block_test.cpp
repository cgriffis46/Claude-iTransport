// Host test for ZephyrSpiBlockTransport against stand-in Zephyr headers
// (sim/zephyr/): the buffer sets it gives spi_transceive_cb(), busy until
// the completion callback, errors, the shared bus lock and the onDone
// hook. Build as one line:
//
//   g++ -std=c++17 -Wall -Wextra -I../../inc -I../../hw/zephyr/inc -Isim zephyr_spi_block_test.cpp
//       ../../hw/zephyr/src/ZephyrSpiBlockTransport.cpp -o zephyr_spi_block_test
#include <cstdio>
#include <cstring>
#include <vector>
#include "ZephyrSpiBlockTransport.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const struct device g_spi1 = {"spi1"};
static const struct spi_dt_spec g_spec = {&g_spi1, {1000000, 0x0100, 0}};

static int g_done = 0;
static void* g_doneCtx = nullptr;
static void onDone(void* ctx) { ++g_done; g_doneCtx = ctx; }

static std::vector<uint8_t> bytes(const spi_buf& b) {
    const uint8_t* p = static_cast<const uint8_t*>(b.buf);
    return std::vector<uint8_t>(p, p + b.len);
}

int main() {
    // A write: the header (copied), then the caller's data, one call.
    {
        g_spi = SpiSim();
        int ctx = 0;
        ZephyrSpiBlockTransport t(&g_spec, nullptr, onDone, &ctx);
        uint8_t hdr[3] = {0x0D, 0x07, 0x40};        // SX126x WriteRegister 0x0740
        const uint8_t data[2] = {0x14, 0x24};
        CHECK(t.beginWrite(hdr, 3, data, 2));
        hdr[0] = 0xFF;                               // the caller's header may change at once
        CHECK(g_spi.calls == 1 && g_spi.dev == &g_spi1 && g_spi.config == &g_spec.config);
        CHECK(g_spi.tx.size() == 2 && bytes(g_spi.tx[0]) == std::vector<uint8_t>({0x0D, 0x07, 0x40}));
        CHECK(g_spi.tx[1].buf == data && g_spi.tx[1].len == 2);   // straight from the caller's buffer
        CHECK(g_spi.rxSetNull);
        CHECK(t.isBusy());
        CHECK(!t.beginWrite(hdr, 3, data, 2) && g_spi.calls == 1);   // one at a time
        g_spi.complete();
        CHECK(!t.isBusy() && !t.lastOpFailed() && g_done == 1 && g_doneCtx == &ctx);
    }
    // A read: the header out, its bytes thrown away (a NULL rx buffer),
    // then the data into the caller's buffer; nothing sent after the
    // header (the controller's overrun character goes out).
    {
        g_spi = SpiSim();
        ZephyrSpiBlockTransport t(&g_spec);
        const uint8_t hdr[4] = {0x1D, 0x03, 0x20, 0x00};   // ReadRegister 0x0320, NOP
        uint8_t out[8];
        CHECK(t.beginRead(hdr, 4, out, 8));
        CHECK(g_spi.tx.size() == 1 && bytes(g_spi.tx[0]) == std::vector<uint8_t>(hdr, hdr + 4));
        CHECK(!g_spi.rxSetNull && g_spi.rx.size() == 2);
        CHECK(g_spi.rx[0].buf == nullptr && g_spi.rx[0].len == 4);
        CHECK(g_spi.rx[1].buf == out && g_spi.rx[1].len == 8);
        g_spi.complete();
        CHECK(!t.isBusy() && !t.lastOpFailed());
        // A header only (a command without parameters), and data only.
        CHECK(t.beginWrite(hdr, 1, nullptr, 0) && g_spi.tx.size() == 1 && g_spi.tx[0].len == 1);
        g_spi.complete();
        CHECK(t.beginRead(nullptr, 0, out, 3) && g_spi.tx.empty() && g_spi.rx.size() == 1 && g_spi.rx[0].buf == out);
        g_spi.complete();
        // Not carried: nothing at all, too long a header, a missing buffer.
        CHECK(!t.beginWrite(nullptr, 0, nullptr, 0));
        uint8_t big[9] = {0};
        CHECK(!t.beginWrite(big, 9, nullptr, 0));
        CHECK(!t.beginRead(hdr, 2, nullptr, 4));
        CHECK(!t.beginWrite(nullptr, 2, out, 1));
    }
    // Errors: a transfer that finishes badly; one Zephyr refuses.
    {
        g_spi = SpiSim();
        ZephyrSpiBlockTransport t(&g_spec);
        const uint8_t hdr[1] = {0xC0};
        uint8_t s;
        CHECK(t.beginRead(hdr, 1, &s, 1));
        g_spi.complete(-5);   // -EIO
        CHECK(!t.isBusy() && t.lastOpFailed() && t.errors() == 1);
        CHECK(t.beginRead(hdr, 1, &s, 1));   // the next one starts clean
        CHECK(!t.lastOpFailed());
        g_spi.complete();
        g_spi.refuseWith = -16;
        CHECK(!t.beginRead(hdr, 1, &s, 1) && !t.isBusy() && t.refused() == 1);
        CHECK(t.beginRead(hdr, 1, &s, 1));   // and after that, fine
        g_spi.complete();
        // No spec: nothing.
        ZephyrSpiBlockTransport none(nullptr);
        CHECK(!none.beginRead(hdr, 1, &s, 1));
    }
    // Two transports on one bus share a lock: the second is refused at
    // once while the first is in flight, not left waiting in Zephyr.
    {
        g_spi = SpiSim();
        K_SEM_DEFINE(lock, 1, 1);
        ZephyrSpiBlockTransport a(&g_spec, &lock), b(&g_spec, &lock);
        const uint8_t hdr[1] = {0xC0};
        uint8_t s;
        CHECK(a.beginRead(hdr, 1, &s, 1) && lock.count == 0);
        CHECK(!b.beginRead(hdr, 1, &s, 1) && b.refused() == 1 && g_spi.calls == 1);
        g_spi.complete();
        CHECK(lock.count == 1 && !a.isBusy());
        CHECK(b.beginRead(hdr, 1, &s, 1) && lock.count == 0);
        g_spi.complete(-5);
        CHECK(lock.count == 1 && b.lastOpFailed());   // given back on an error too
        g_spi.refuseWith = -22;
        CHECK(!a.beginRead(hdr, 1, &s, 1) && lock.count == 1);   // and when Zephyr refuses
    }
    std::printf("zephyr_spi_block_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
