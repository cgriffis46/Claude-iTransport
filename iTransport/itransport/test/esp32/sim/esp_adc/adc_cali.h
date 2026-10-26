#pragma once
// Stand-in for ESP-IDF's esp_adc/adc_cali.h (v5.3.2): a calibration handle
// per channel that turns a raw 12 bit result into millivolts with a known
// line (offset + raw * gain), so tests can predict it.
#include <vector>
#include "esp_adc/adc_continuous.h"
struct adc_cali_scheme_t {
    adc_unit_t unit; adc_channel_t chan; adc_atten_t atten; adc_bitwidth_t bitwidth;
    int offsetMv = 0;
    double mvPerCount = 3100.0 / 4095.0;
};
typedef adc_cali_scheme_t* adc_cali_handle_t;
struct SimCali {
    std::vector<adc_cali_scheme_t*> all;
    esp_err_t failCreate = ESP_OK;
    void reset() { for (auto* c : all) delete c; *this = SimCali(); }
};
inline SimCali& simCali() { static SimCali s; return s; }
inline esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t h, int raw, int* mv) {
    if (h == nullptr) return ESP_ERR_INVALID_ARG;
    *mv = h->offsetMv + static_cast<int>(raw * h->mvPerCount + 0.5);
    return ESP_OK;
}
