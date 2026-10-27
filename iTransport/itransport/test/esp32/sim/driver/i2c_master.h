#pragma once
// Stand-in for ESP-IDF's driver/i2c_master.h (v5.3.2): the names and
// signatures EspIdfI2CTransport uses, copied from the real header, over a
// simulated bus of register-style chips (an address, 256 registers, a
// pointer that a write's first byte sets and reads move on).
#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>
#include "esp_err.h"

typedef int i2c_port_num_t;
typedef enum { I2C_NUM_0 = 0, I2C_NUM_1 } i2c_port_t;
typedef enum { I2C_ADDR_BIT_LEN_7 = 0 } i2c_addr_bit_len_t;
typedef enum { I2C_CLK_SRC_DEFAULT = 1 } i2c_clock_source_t;
typedef int gpio_num_t;

typedef struct {
    i2c_port_num_t i2c_port;
    gpio_num_t sda_io_num;
    gpio_num_t scl_io_num;
    union {
        i2c_clock_source_t clk_source;
    };
    uint8_t glitch_ignore_cnt;
    int intr_priority;
    size_t trans_queue_depth;
    struct {
        uint32_t enable_internal_pullup: 1;
    } flags;
} i2c_master_bus_config_t;

typedef struct {
    i2c_addr_bit_len_t dev_addr_length;
    uint16_t device_address;
    uint32_t scl_speed_hz;
    uint32_t scl_wait_us;
    struct {
        uint32_t disable_ack_check: 1;
    } flags;
} i2c_device_config_t;

struct SimI2cDev;
typedef struct SimI2cBus* i2c_master_bus_handle_t;
typedef struct SimI2cDev* i2c_master_dev_handle_t;

struct SimI2cChip {
    uint8_t reg[256] = {0};
    uint8_t ptr = 0;
    std::vector<std::vector<uint8_t>> writes;   // each write, whole
    int     reads = 0;
};

struct SimI2cDev {
    i2c_device_config_t cfg;
};

struct SimI2cBus {
    i2c_master_bus_config_t cfg;
};

struct SimI2c {
    bool                          busMade = false;
    i2c_master_bus_config_t       busCfg{};
    SimI2cBus                     bus{};
    std::vector<SimI2cDev*>       devs;
    std::map<uint8_t, SimI2cChip> chips;        // what answers
    esp_err_t                     failNewBus = ESP_OK;
    esp_err_t                     failNext = ESP_OK;   // the next transfer returns this
    bool                          failAddDevice = false;
    int                           probes = 0;
    int                           lastProbeTimeout = 0;
    int                           lastTimeout = 0;
    int                           resets = 0;
    int                           transfers = 0;
    void reset() { for (SimI2cDev* d : devs) delete d; *this = SimI2c(); }
};
inline SimI2c& simI2c() { static SimI2c s; return s; }

inline esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t* c, i2c_master_bus_handle_t* ret) {
    if (simI2c().failNewBus != ESP_OK) return simI2c().failNewBus;
    simI2c().busMade = true;
    simI2c().busCfg = *c;
    simI2c().bus.cfg = *c;
    *ret = &simI2c().bus;
    return ESP_OK;
}
inline esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t, const i2c_device_config_t* c, i2c_master_dev_handle_t* ret) {
    if (simI2c().failAddDevice) return ESP_ERR_NO_MEM;
    SimI2cDev* d = new SimI2cDev{*c};
    simI2c().devs.push_back(d);
    *ret = d;
    return ESP_OK;
}

// A transfer: the fault asked for, else NACK (ESP_ERR_INVALID_STATE, as the
// real driver returns for any failed transaction) if nothing is there.
inline esp_err_t simI2cStart(i2c_master_dev_handle_t d, int timeout, SimI2cChip** chip) {
    ++simI2c().transfers;
    simI2c().lastTimeout = timeout;
    if (simI2c().failNext != ESP_OK) {
        const esp_err_t e = simI2c().failNext;
        simI2c().failNext = ESP_OK;
        return e;
    }
    auto it = simI2c().chips.find(static_cast<uint8_t>(d->cfg.device_address));
    if (it == simI2c().chips.end()) return ESP_ERR_INVALID_STATE;
    *chip = &it->second;
    return ESP_OK;
}
inline void simI2cWrite(SimI2cChip* c, const uint8_t* b, size_t n) {
    c->writes.push_back(std::vector<uint8_t>(b, b + n));
    c->ptr = b[0];
    for (size_t i = 1; i < n; ++i) c->reg[c->ptr++] = b[i];
}
inline void simI2cRead(SimI2cChip* c, uint8_t* b, size_t n) {
    ++c->reads;
    for (size_t i = 0; i < n; ++i) b[i] = c->reg[c->ptr++];
}
inline esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t* w, size_t wn, int t) {
    SimI2cChip* c = nullptr;
    const esp_err_t e = simI2cStart(d, t, &c);
    if (e == ESP_OK) simI2cWrite(c, w, wn);
    return e;
}
inline esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t* w, size_t wn, uint8_t* r, size_t rn, int t) {
    SimI2cChip* c = nullptr;
    const esp_err_t e = simI2cStart(d, t, &c);
    if (e == ESP_OK) { simI2cWrite(c, w, wn); simI2cRead(c, r, rn); }
    return e;
}
inline esp_err_t i2c_master_receive(i2c_master_dev_handle_t d, uint8_t* r, size_t rn, int t) {
    SimI2cChip* c = nullptr;
    const esp_err_t e = simI2cStart(d, t, &c);
    if (e == ESP_OK) simI2cRead(c, r, rn);
    return e;
}
inline esp_err_t i2c_master_probe(i2c_master_bus_handle_t, uint16_t address, int t) {
    ++simI2c().probes;
    simI2c().lastProbeTimeout = t;
    return simI2c().chips.count(static_cast<uint8_t>(address)) ? ESP_OK : ESP_ERR_NOT_FOUND;
}
inline esp_err_t i2c_master_bus_reset(i2c_master_bus_handle_t) {
    ++simI2c().resets;
    return ESP_OK;
}
