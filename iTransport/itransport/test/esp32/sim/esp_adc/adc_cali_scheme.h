#pragma once
// Stand-in for ESP-IDF's esp_adc/adc_cali_scheme.h (v5.3.2), the S3's
// curve fitting scheme.
#include <cstring>
#include "esp_adc/adc_cali.h"
#define ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED 1
typedef struct {
    adc_unit_t unit_id;
    adc_channel_t chan;
    adc_atten_t atten;
    adc_bitwidth_t bitwidth;
} adc_cali_curve_fitting_config_t;
inline esp_err_t adc_cali_create_scheme_curve_fitting(const adc_cali_curve_fitting_config_t* c,
                                                      adc_cali_handle_t* out) {
    if (simCali().failCreate != ESP_OK) return simCali().failCreate;
    adc_cali_scheme_t* h = new adc_cali_scheme_t;
    h->unit = c->unit_id; h->chan = c->chan; h->atten = c->atten; h->bitwidth = c->bitwidth;
    simCali().all.push_back(h);
    *out = h;
    return ESP_OK;
}
