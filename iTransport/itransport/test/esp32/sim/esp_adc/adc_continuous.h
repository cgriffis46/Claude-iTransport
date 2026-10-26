#pragma once
// Stand-in for ESP-IDF's esp_adc/adc_continuous.h (v5.3.2) and the
// esp32s3 types it brings in (hal/adc_types.h, soc_caps.h): the names
// EspIdfAdcScanner uses, over a simulated DMA that hands out frames the test
// queues. Layouts and values as in ESP-IDF for the ESP32-S3.
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>
#include "esp_err.h"

#define SOC_ADC_DIGI_RESULT_BYTES        (4)
#define SOC_ADC_DIGI_DATA_BYTES_PER_CONV (4)
#define SOC_ADC_DIGI_MAX_BITWIDTH        (12)

typedef enum { ADC_UNIT_1, ADC_UNIT_2 } adc_unit_t;
typedef enum {
    ADC_CHANNEL_0, ADC_CHANNEL_1, ADC_CHANNEL_2, ADC_CHANNEL_3, ADC_CHANNEL_4,
    ADC_CHANNEL_5, ADC_CHANNEL_6, ADC_CHANNEL_7, ADC_CHANNEL_8, ADC_CHANNEL_9,
} adc_channel_t;
typedef enum { ADC_ATTEN_DB_0 = 0, ADC_ATTEN_DB_2_5 = 1, ADC_ATTEN_DB_6 = 2, ADC_ATTEN_DB_12 = 3 } adc_atten_t;
typedef enum { ADC_BITWIDTH_DEFAULT = 0, ADC_BITWIDTH_12 = 12 } adc_bitwidth_t;
typedef enum { ADC_CONV_SINGLE_UNIT_1 = 1, ADC_CONV_SINGLE_UNIT_2 = 2 } adc_digi_convert_mode_t;
typedef enum { ADC_DIGI_OUTPUT_FORMAT_TYPE1, ADC_DIGI_OUTPUT_FORMAT_TYPE2 } adc_digi_output_format_t;

typedef struct {
    uint8_t atten;
    uint8_t channel;
    uint8_t unit;
    uint8_t bit_width;
} adc_digi_pattern_config_t;

typedef struct {
    union {
        struct {
            uint32_t data:          12;
            uint32_t reserved12:    1;
            uint32_t channel:       4;
            uint32_t unit:          1;
            uint32_t reserved17_31: 14;
        } type2;
        uint32_t val;
    };
} adc_digi_output_data_t;

typedef struct {
    uint32_t max_store_buf_size;
    uint32_t conv_frame_size;
    struct { uint32_t flush_pool: 1; } flags;
} adc_continuous_handle_cfg_t;

typedef struct {
    uint32_t pattern_num;
    adc_digi_pattern_config_t* adc_pattern;
    uint32_t sample_freq_hz;
    adc_digi_convert_mode_t conv_mode;
    adc_digi_output_format_t format;
} adc_continuous_config_t;

struct adc_continuous_ctx_t {
    adc_continuous_handle_cfg_t cfg;
    adc_continuous_config_t     config;
    std::vector<adc_digi_pattern_config_t> patterns;
    bool configured = false, started = false;
};
typedef adc_continuous_ctx_t* adc_continuous_handle_t;

struct SimAdc {
    std::vector<adc_continuous_ctx_t*> handles;
    std::deque<std::vector<uint8_t>> frames;     // what the DMA has filled, in order
    esp_err_t failNew = ESP_OK, failConfig = ESP_OK, failStart = ESP_OK;
    esp_err_t failRead = ESP_OK;                 // the next read returns this
    std::vector<uint32_t> readTimeouts;
    void reset() { for (auto* h : handles) delete h; *this = SimAdc(); }
    // A conversion result as the S3's DMA writes it.
    static void put(std::vector<uint8_t>& f, unsigned unit, unsigned chan, unsigned raw) {
        adc_digi_output_data_t d;
        d.val = 0;
        d.type2.data = raw & 0xFFF;
        d.type2.channel = chan & 0xF;
        d.type2.unit = unit & 1;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&d);
        f.insert(f.end(), p, p + 4);
    }
};
inline SimAdc& simAdc() { static SimAdc s; return s; }

inline esp_err_t adc_continuous_new_handle(const adc_continuous_handle_cfg_t* c, adc_continuous_handle_t* out) {
    if (simAdc().failNew != ESP_OK) return simAdc().failNew;
    adc_continuous_ctx_t* h = new adc_continuous_ctx_t;
    h->cfg = *c;
    simAdc().handles.push_back(h);
    *out = h;
    return ESP_OK;
}
inline esp_err_t adc_continuous_config(adc_continuous_handle_t h, const adc_continuous_config_t* c) {
    if (simAdc().failConfig != ESP_OK) return simAdc().failConfig;
    h->config = *c;
    h->patterns.assign(c->adc_pattern, c->adc_pattern + c->pattern_num);
    h->config.adc_pattern = nullptr;
    h->configured = true;
    return ESP_OK;
}
inline esp_err_t adc_continuous_start(adc_continuous_handle_t h) {
    if (simAdc().failStart != ESP_OK) return simAdc().failStart;
    if (!h->configured) return ESP_ERR_INVALID_STATE;
    h->started = true;
    return ESP_OK;
}
// Returns up to length_max bytes of the oldest frame; ESP_ERR_TIMEOUT when
// there is none (the real one waits timeout_ms first).
inline esp_err_t adc_continuous_read(adc_continuous_handle_t h, uint8_t* buf, uint32_t length_max,
                                     uint32_t* out_length, uint32_t timeout_ms) {
    simAdc().readTimeouts.push_back(timeout_ms);
    *out_length = 0;
    if (!h->started) return ESP_ERR_INVALID_STATE;
    if (simAdc().failRead != ESP_OK) { esp_err_t e = simAdc().failRead; simAdc().failRead = ESP_OK; return e; }
    if (simAdc().frames.empty()) return ESP_ERR_TIMEOUT;
    std::vector<uint8_t>& f = simAdc().frames.front();
    const uint32_t n = f.size() < length_max ? static_cast<uint32_t>(f.size()) : length_max;
    std::memcpy(buf, f.data(), n);
    f.erase(f.begin(), f.begin() + n);
    if (f.empty()) simAdc().frames.pop_front();
    *out_length = n;
    return ESP_OK;
}
