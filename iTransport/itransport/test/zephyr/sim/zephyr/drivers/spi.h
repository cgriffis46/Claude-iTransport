// Stand-in for Zephyr's <zephyr/drivers/spi.h>, for zephyr_spi_block_test.
// The structures carry the fields ZephyrSpiBlockTransport uses, with
// Zephyr's names; spi_transceive_cb() records the call and leaves the
// test to finish it, as the SPI interrupt would.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

struct device { const char* name; };
struct spi_config { uint32_t frequency; uint16_t operation; uint16_t slave; };
struct spi_dt_spec { const struct device* bus; struct spi_config config; };
struct spi_buf { void* buf; size_t len; };
struct spi_buf_set { const struct spi_buf* buffers; size_t count; };
typedef void (*spi_callback_t)(const struct device* dev, int result, void* data);

struct SpiSim {
    // The last call, as it was given.
    const struct device* dev = nullptr;
    const struct spi_config* config = nullptr;
    std::vector<spi_buf> tx, rx;
    bool rxSetNull = false;
    spi_callback_t cb = nullptr;
    void* data = nullptr;
    int calls = 0;
    int refuseWith = 0;   // nonzero: the next call returns this
    bool inFlight = false;
    // The interrupt: finish the transfer with `result`.
    void complete(int result = 0) { inFlight = false; cb(dev, result, data); }
};
inline SpiSim g_spi;

inline int spi_transceive_cb(const struct device* dev, const struct spi_config* config,
                             const struct spi_buf_set* tx, const struct spi_buf_set* rx,
                             spi_callback_t cb, void* data) {
    ++g_spi.calls;
    if (g_spi.refuseWith) { const int r = g_spi.refuseWith; g_spi.refuseWith = 0; return r; }
    g_spi.dev = dev; g_spi.config = config; g_spi.cb = cb; g_spi.data = data;
    g_spi.tx.assign(tx->buffers, tx->buffers + tx->count);
    g_spi.rxSetNull = rx == nullptr;
    if (rx) g_spi.rx.assign(rx->buffers, rx->buffers + rx->count); else g_spi.rx.clear();
    g_spi.inFlight = true;
    return 0;
}
