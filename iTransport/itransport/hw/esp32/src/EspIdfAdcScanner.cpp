#include "EspIdfAdcScanner.h"
#include <cstring>

iAnalogInput* EspIdfAdcScanner::addChannel(adc_channel_t channel) {
    if (adc_ != nullptr || nCh_ >= kMaxChannels) return nullptr;
    for (size_t i = 0; i < nCh_; ++i) {
        if (ch_[i].ch == channel) return nullptr;
    }
    ch_[nCh_].ch = channel;
    return &ch_[nCh_++];
}

esp_err_t EspIdfAdcScanner::begin() {
    if (adc_ != nullptr) return ESP_ERR_INVALID_STATE;
    if (nCh_ == 0 || config_.frameBytes == 0 || config_.frameBytes > sizeof frame_ ||
        config_.frameBytes % SOC_ADC_DIGI_DATA_BYTES_PER_CONV != 0) {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t i = 0; i < nCh_; ++i) {
        adc_cali_curve_fitting_config_t cc;
        std::memset(&cc, 0, sizeof cc);
        cc.unit_id = ADC_UNIT_1;
        cc.chan = ch_[i].ch;
        cc.atten = config_.atten;
        cc.bitwidth = ADC_BITWIDTH_12;
        esp_err_t err = adc_cali_create_scheme_curve_fitting(&cc, &ch_[i].cali);
        if (err != ESP_OK) return err;
    }

    adc_continuous_handle_cfg_t hc;
    std::memset(&hc, 0, sizeof hc);
    hc.max_store_buf_size = config_.frameBytes * 4;
    hc.conv_frame_size = config_.frameBytes;
    esp_err_t err = adc_continuous_new_handle(&hc, &adc_);
    if (err != ESP_OK) {
        adc_ = nullptr;
        return err;
    }

    adc_digi_pattern_config_t pattern[kMaxChannels];
    std::memset(pattern, 0, sizeof pattern);
    for (size_t i = 0; i < nCh_; ++i) {
        pattern[i].atten = static_cast<uint8_t>(config_.atten);
        // Not masked to 3 bits as ESP-IDF's continuous_read example does:
        // the S3's pattern table holds a 4 bit channel (hal/esp32s3/
        // adc_ll.h), and ADC1 has channels 0..9 there.
        pattern[i].channel = static_cast<uint8_t>(ch_[i].ch);
        pattern[i].unit = ADC_UNIT_1;
        pattern[i].bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;
    }
    adc_continuous_config_t dc;
    std::memset(&dc, 0, sizeof dc);
    dc.pattern_num = static_cast<uint32_t>(nCh_);
    dc.adc_pattern = pattern;
    dc.sample_freq_hz = config_.sampleHz;
    dc.conv_mode = ADC_CONV_SINGLE_UNIT_1;
    dc.format = ADC_DIGI_OUTPUT_FORMAT_TYPE2;
    err = adc_continuous_config(adc_, &dc);
    if (err != ESP_OK) return err;
    err = adc_continuous_start(adc_);
    if (err != ESP_OK) return err;

    windowStart_ = nowMs();
    if (xTaskCreate(&EspIdfAdcScanner::task, "adc_scan", config_.taskStackBytes, this,
                    config_.taskPriority, &task_) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

uint32_t EspIdfAdcScanner::nowMs() const {
    return static_cast<uint32_t>(static_cast<uint64_t>(xTaskGetTickCount()) * 1000u / configTICK_RATE_HZ);
}

bool EspIdfAdcScanner::pump(uint32_t timeoutMs) {
    if (adc_ == nullptr) return false;
    uint32_t got = 0;
    const esp_err_t err = adc_continuous_read(adc_, frame_, config_.frameBytes, &got, timeoutMs);
    bool read = false;
    if (err == ESP_OK) {
        read = true;
        ++frames_;
        for (uint32_t i = 0; i + SOC_ADC_DIGI_RESULT_BYTES <= got; i += SOC_ADC_DIGI_RESULT_BYTES) {
            adc_digi_output_data_t d;
            std::memcpy(&d, frame_ + i, sizeof d);
            const uint32_t chan = d.type2.channel;
            bool ours = false;
            if (d.type2.unit == 0) {            // ADC1
                for (size_t c = 0; c < nCh_; ++c) {
                    if (static_cast<uint32_t>(ch_[c].ch) == chan) {
                        ch_[c].sum += d.type2.data;
                        ++ch_[c].count;
                        ours = true;
                        break;
                    }
                }
            }
            if (!ours) ++foreign_;              // invalid or another channel's: dropped
        }
    } else if (err != ESP_ERR_TIMEOUT) {
        ++readErrors_;
    }
    const uint32_t now = nowMs();
    if (now - windowStart_ >= config_.windowMs) {
        publishWindow(now);
        windowStart_ = now;
    }
    return read;
}

void EspIdfAdcScanner::publishWindow(uint32_t now) {
    for (size_t c = 0; c < nCh_; ++c) {
        Channel& ch = ch_[c];
        AnalogSample s;
        s.atMs = now;
        if (ch.count > 0) {
            const int raw = static_cast<int>((ch.sum + ch.count / 2) / ch.count);
            int mv = 0;
            if (adc_cali_raw_to_voltage(ch.cali, raw, &mv) == ESP_OK) {
                s.milliVolts = mv;
                s.samples = static_cast<uint16_t>(ch.count > 0xFFFF ? 0xFFFF : ch.count);
                s.valid = true;
            }
        }
        ch.publish(s);
        ch.sum = 0;
        ch.count = 0;
    }
}

void EspIdfAdcScanner::Channel::publish(const AnalogSample& s) {
    seq.fetch_add(1, std::memory_order_acq_rel);          // odd: being written
    mv.store(s.milliVolts, std::memory_order_relaxed);
    atMs.store(s.atMs, std::memory_order_relaxed);
    samples.store(s.samples, std::memory_order_relaxed);
    valid.store(s.valid, std::memory_order_relaxed);
    seq.fetch_add(1, std::memory_order_release);          // even: done
}

AnalogSample EspIdfAdcScanner::Channel::read() const {
    AnalogSample s;
    for (int tries = 0; tries < 8; ++tries) {
        const uint32_t a = seq.load(std::memory_order_acquire);
        if (a & 1u) continue;                               // a publish is under way
        s.milliVolts = mv.load(std::memory_order_relaxed);
        s.atMs = atMs.load(std::memory_order_relaxed);
        s.samples = samples.load(std::memory_order_relaxed);
        s.valid = valid.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        if (seq.load(std::memory_order_relaxed) == a) return s;
    }
    return AnalogSample();                                  // couldn't get a whole one: not valid
}

void EspIdfAdcScanner::task(void* self) {
    EspIdfAdcScanner* s = static_cast<EspIdfAdcScanner*>(self);
    for (;;) s->pump(s->config_.windowMs);
}
