#pragma once
// Stand-in for ESP-IDF's driver/i2c_master.h (v5.3.2): the names
// EspIdfI2CBus and EspIdfI2CTransport use, over simulated devices that
// each hold 256 byte registers behind a register pointer (a write's
// first byte), as most sensors do.
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include "esp_err.h"

typedef int i2c_port_num_t;
typedef int gpio_num_t;
typedef enum { I2C_CLK_SRC_DEFAULT = 1 } i2c_clock_source_t;
typedef enum { I2C_ADDR_BIT_LEN_7 = 0, I2C_ADDR_BIT_LEN_10 = 1 } i2c_addr_bit_len_t;

typedef struct {
    i2c_port_num_t i2c_port;
    gpio_num_t sda_io_num;
    gpio_num_t scl_io_num;
    union { i2c_clock_source_t clk_source; };
    uint8_t glitch_ignore_cnt;
    int intr_priority;
    size_t trans_queue_depth;
    struct { uint32_t enable_internal_pullup: 1; } flags;
} i2c_master_bus_config_t;

typedef struct {
    i2c_addr_bit_len_t dev_addr_length;
    uint16_t device_address;
    uint32_t scl_speed_hz;
    uint32_t scl_wait_us;
    struct { uint32_t disable_ack_check: 1; } flags;
} i2c_device_config_t;

// A simulated device. present: answers its address. timeout: the next
// transfers time out (clock held low). The model for a command-style
// chip is the same: written bytes land at regs[ptr...].
struct SimI2cDevice {
    bool    present = true;
    int     timeouts = 0;           // this many transfers time out, then normal
    uint8_t ptr = 0;
    uint8_t regs[256] = {0};
    std::vector<std::vector<uint8_t>> writes;   // every write, as sent
    int     reads = 0;
    // Called after each write (the device reacting: starting a
    // conversion, say).
    void  (*onWrite)(SimI2cDevice& d, const uint8_t* data, size_t len, void* ctx) = nullptr;
    void* ctx = nullptr;
};

struct i2c_master_bus_t { i2c_master_bus_config_t config; };
struct i2c_master_dev_t { i2c_master_bus_t* bus; i2c_device_config_t config; bool removed; };
typedef i2c_master_bus_t* i2c_master_bus_handle_t;
typedef i2c_master_dev_t* i2c_master_dev_handle_t;

struct SimI2c {
    std::vector<i2c_master_bus_t*> buses;
    std::vector<i2c_master_dev_t*> devs;
    std::map<uint16_t, SimI2cDevice> chips;     // by 7 bit address
    esp_err_t failNewBus = ESP_OK, failAddDevice = ESP_OK;
    std::vector<int> timeoutsMs;                // each transfer's xfer_timeout_ms
    int probes = 0;
    void reset() {
        for (auto* b : buses) delete b;
        for (auto* d : devs) delete d;
        *this = SimI2c();
    }
};
inline SimI2c& simI2c() { static SimI2c s; return s; }

inline esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t* c, i2c_master_bus_handle_t* out) {
    if (simI2c().failNewBus != ESP_OK) return simI2c().failNewBus;
    i2c_master_bus_t* b = new i2c_master_bus_t;
    b->config = *c;
    simI2c().buses.push_back(b);
    *out = b;
    return ESP_OK;
}
inline esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t b, const i2c_device_config_t* c,
                                           i2c_master_dev_handle_t* out) {
    if (b == nullptr) return ESP_ERR_INVALID_ARG;
    if (simI2c().failAddDevice != ESP_OK) return simI2c().failAddDevice;
    i2c_master_dev_t* d = new i2c_master_dev_t{b, *c, false};
    simI2c().devs.push_back(d);
    *out = d;
    return ESP_OK;
}
inline esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t d) {
    d->removed = true;
    return ESP_OK;
}

// Where a transfer to this device lands: NACK, timeout, or the chip.
inline esp_err_t simI2cStart(i2c_master_dev_handle_t d, int timeoutMs, SimI2cDevice** chip) {
    simI2c().timeoutsMs.push_back(timeoutMs);
    auto it = simI2c().chips.find(d->config.device_address);
    if (it == simI2c().chips.end() || !it->second.present) return ESP_FAIL;   // the driver's NACK error
    if (it->second.timeouts > 0) { --it->second.timeouts; return ESP_ERR_TIMEOUT; }
    *chip = &it->second;
    return ESP_OK;
}
inline void simI2cWrite(SimI2cDevice& c, const uint8_t* w, size_t n) {
    c.writes.push_back(std::vector<uint8_t>(w, w + n));
    if (n == 0) return;
    c.ptr = w[0];
    for (size_t i = 1; i < n; ++i) c.regs[static_cast<uint8_t>(c.ptr + i - 1)] = w[i];
    if (c.onWrite) c.onWrite(c, w, n, c.ctx);
}
inline void simI2cRead(SimI2cDevice& c, uint8_t* r, size_t n) {
    ++c.reads;
    for (size_t i = 0; i < n; ++i) r[i] = c.regs[static_cast<uint8_t>(c.ptr + i)];
}

inline esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t* w, size_t n, int t) {
    if (d == nullptr || w == nullptr || n == 0) return ESP_ERR_INVALID_ARG;
    SimI2cDevice* c = nullptr;
    esp_err_t e = simI2cStart(d, t, &c);
    if (e != ESP_OK) return e;
    simI2cWrite(*c, w, n);
    return ESP_OK;
}
inline esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t* w, size_t wn,
                                             uint8_t* r, size_t rn, int t) {
    if (d == nullptr || w == nullptr || wn == 0 || r == nullptr || rn == 0) return ESP_ERR_INVALID_ARG;
    SimI2cDevice* c = nullptr;
    esp_err_t e = simI2cStart(d, t, &c);
    if (e != ESP_OK) return e;
    c->writes.push_back(std::vector<uint8_t>(w, w + wn));
    c->ptr = w[0];
    simI2cRead(*c, r, rn);
    return ESP_OK;
}
inline esp_err_t i2c_master_receive(i2c_master_dev_handle_t d, uint8_t* r, size_t n, int t) {
    if (d == nullptr || r == nullptr || n == 0) return ESP_ERR_INVALID_ARG;
    SimI2cDevice* c = nullptr;
    esp_err_t e = simI2cStart(d, t, &c);
    if (e != ESP_OK) return e;
    simI2cRead(*c, r, n);
    return ESP_OK;
}
inline esp_err_t i2c_master_probe(i2c_master_bus_handle_t b, uint16_t addr, int t) {
    (void)b;
    ++simI2c().probes;
    simI2c().timeoutsMs.push_back(t);
    auto it = simI2c().chips.find(addr);
    return (it != simI2c().chips.end() && it->second.present) ? ESP_OK : ESP_ERR_NOT_FOUND;
}
