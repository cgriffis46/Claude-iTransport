#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_continuous.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "iAnalogInput.h"

// ADC1 channels on an ESP32-S3 (or C3/C6: TYPE2 output), sampled by the
// ADC's own DMA (ESP-IDF's continuous mode, checked against v5.3.2's
// esp_adc) and averaged, each channel an iAnalogInput:
//
//   EspIdfAdcScanner::Config ac;               // 2 kHz total, 200 ms windows
//   static EspIdfAdcScanner adc(ac);
//   iAnalogInput* ph = adc.addChannel(ADC_CHANNEL_4);   // GPIO5 on the S3
//   iAnalogInput* ec = adc.addChannel(ADC_CHANNEL_5);   // GPIO6
//   adc.begin();                               // ESP_OK, or the first error
//
// Why continuous mode and not adc_oneshot_read(): in v5.3.2 the one-shot
// read waits for the conversion in a loop (adc_oneshot_hal_convert()) inside
// a critical section, a spin with interrupts masked. In continuous mode the
// conversions run by DMA and the scanner's task sleeps in
// adc_continuous_read() (a ring buffer receive with a timeout) until a frame
// is ready. Nothing else waits: read() hands back the last published
// average.
//
// Each window (windowMs) every channel's raw conversions are averaged and
// the mean is turned into millivolts by ESP-IDF's curve fitting calibration
// for that channel (the S3's scheme; eFuse values per chip). Averaging
// before calibrating is a slight approximation where the curve bends; at
// 12 dB attenuation the S3's useful range is about 0..3.1 V (general
// knowledge, ESP-IDF's documentation). A channel with no conversion in a
// window, or a read that fails, publishes valid = false.
//
// ADC1 only: on the S3, ADC2 is shared with Wi-Fi.
class EspIdfAdcScanner {
public:
    static constexpr size_t kMaxChannels = 8;

    struct Config {
        uint32_t    sampleHz = 2000;         // conversions a second, all channels together (611..83333 on the S3)
        uint32_t    windowMs = 200;          // averaging window
        adc_atten_t atten = ADC_ATTEN_DB_12; // full scale ~3.1 V
        uint32_t    frameBytes = 256;        // one DMA frame: 64 conversions of 4 bytes
        UBaseType_t taskPriority = 5;
        uint32_t    taskStackBytes = 3072;   // ESP-IDF counts stacks in bytes
    };

    explicit EspIdfAdcScanner(const Config& config) : config_(config) {}
    EspIdfAdcScanner(const EspIdfAdcScanner&) = delete;
    EspIdfAdcScanner& operator=(const EspIdfAdcScanner&) = delete;

    // Before begin(): an ADC1 channel to sample. The input stays valid as
    // long as the scanner. nullptr if there are kMaxChannels already, the
    // channel is already added, or begin() has run.
    iAnalogInput* addChannel(adc_channel_t channel);

    // The calibration per channel, the DMA driver and its pattern, and the
    // task. ESP_OK, or the first error.
    esp_err_t begin();

    // One pass of the task's loop, public for the host test: waits up to
    // timeoutMs for a frame, adds it in, and publishes the averages when
    // the window is over. True if a frame was read.
    bool pump(uint32_t timeoutMs);

    uint32_t frames() const { return frames_; }
    uint32_t readErrors() const { return readErrors_; }    // reads that failed (not timeouts)
    uint32_t foreignSamples() const { return foreign_; }   // results for a channel not ours

private:
    // A seqlock: read() retries while a publish is under way, so it never
    // sees one window's millivolts with another's time.
    struct Channel : iAnalogInput {
        adc_channel_t          ch = ADC_CHANNEL_0;
        adc_cali_handle_t      cali = nullptr;
        uint64_t               sum = 0;      // raw, this window
        uint32_t               count = 0;
        std::atomic<uint32_t>  seq{0};
        std::atomic<int32_t>   mv{0};
        std::atomic<uint32_t>  atMs{0};
        std::atomic<uint16_t>  samples{0};
        std::atomic<bool>      valid{false};
        AnalogSample read() const override;
        void publish(const AnalogSample& s);
    };

    static void task(void* self);
    uint32_t nowMs() const;
    void publishWindow(uint32_t now);

    Config                  config_;
    Channel                 ch_[kMaxChannels];
    size_t                  nCh_ = 0;
    adc_continuous_handle_t adc_ = nullptr;
    TaskHandle_t            task_ = nullptr;
    uint8_t                 frame_[512] = {0};   // one read; frameBytes at most
    uint32_t                windowStart_ = 0;
    uint32_t                frames_ = 0;
    uint32_t                readErrors_ = 0;
    uint32_t                foreign_ = 0;
};
