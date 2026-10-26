// Host test for EspIdfAdcScanner behind stand-in ESP-IDF headers
// (test/esp32/sim/esp_adc: a DMA that hands out the frames the test
// queues, and a calibration with a known line). Covers set-up (a curve
// fitting calibration per channel, ADC1 only, TYPE2, 12 bit, the sample
// rate, the pattern with channels 8 and 9 unmasked), averaging over a
// window and the calibrated millivolts, results for other channels and
// ADC2 dropped, a window with nothing (not valid), a frame split across
// reads, read errors and timeouts, and refusals.
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Iesp32/sim -I../hw/esp32/inc -I../inc esp32/esp32_adc_test.cpp ../hw/esp32/src/EspIdfAdcScanner.cpp -o esp32_adc_test
#include <cstdio>
#include <vector>
#include "EspIdfAdcScanner.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_failures; \
    std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

static void fresh() {
    simRtos().reset();
    simAdc().reset();
    simCali().reset();
}

static int mvOf(int raw) { return static_cast<int>(raw * 3100.0 / 4095.0 + 0.5); }

static void testBegin() {
    fresh();
    EspIdfAdcScanner::Config c;
    EspIdfAdcScanner adc(c);
    CHECK(adc.begin() == ESP_ERR_INVALID_ARG);              // no channels
    iAnalogInput* a = adc.addChannel(ADC_CHANNEL_4);
    iAnalogInput* b = adc.addChannel(ADC_CHANNEL_9);
    CHECK(a && b && !adc.addChannel(ADC_CHANNEL_4));        // once each
    CHECK(!a->read().valid);                                // nothing yet
    CHECK(adc.begin() == ESP_OK);
    CHECK(adc.begin() == ESP_ERR_INVALID_STATE);
    CHECK(!adc.addChannel(ADC_CHANNEL_5));                  // too late
    CHECK(simCali().all.size() == 2);
    CHECK(simCali().all[0]->unit == ADC_UNIT_1 && simCali().all[0]->chan == ADC_CHANNEL_4 &&
          simCali().all[0]->atten == ADC_ATTEN_DB_12 && simCali().all[0]->bitwidth == ADC_BITWIDTH_12);
    const adc_continuous_ctx_t& h = *simAdc().handles.at(0);
    CHECK(h.cfg.conv_frame_size == 256 && h.cfg.max_store_buf_size == 1024);
    CHECK(h.config.sample_freq_hz == 2000 && h.config.conv_mode == ADC_CONV_SINGLE_UNIT_1 &&
          h.config.format == ADC_DIGI_OUTPUT_FORMAT_TYPE2);
    CHECK(h.patterns.size() == 2 && h.patterns[1].channel == 9);    // not masked to 3 bits
    CHECK(h.patterns[0].unit == ADC_UNIT_1 && h.patterns[0].bit_width == 12 && h.patterns[0].atten == ADC_ATTEN_DB_12);
    CHECK(h.started);
    CHECK(simRtos().tasks.size() == 1 && simRtos().tasks[0].priority == 5);
}

static void testAveraging() {
    fresh();
    EspIdfAdcScanner::Config c;
    EspIdfAdcScanner adc(c);
    iAnalogInput* ph = adc.addChannel(ADC_CHANNEL_4);
    iAnalogInput* ec = adc.addChannel(ADC_CHANNEL_5);
    simRtos().ticks = 1000;                                 // 1 kHz ticks: ms
    CHECK(adc.begin() == ESP_OK);

    // One window: ph 1000 and 1002 (mean 1001), ec 2000 x2; a result for
    // channel 6 and one from ADC2 are dropped.
    std::vector<uint8_t> f;
    SimAdc::put(f, 0, 4, 1000); SimAdc::put(f, 0, 5, 2000);
    SimAdc::put(f, 0, 4, 1002); SimAdc::put(f, 0, 5, 2000);
    SimAdc::put(f, 0, 6, 4095); SimAdc::put(f, 1, 4, 4095);
    simAdc().frames.push_back(f);
    simRtos().ticks = 1100;
    CHECK(adc.pump(200));
    CHECK(!ph->read().valid);                               // the window isn't over
    CHECK(adc.foreignSamples() == 2);
    simRtos().ticks = 1200;
    CHECK(!adc.pump(200));                                  // nothing more: a timeout, then publish
    AnalogSample p = ph->read(), e = ec->read();
    CHECK(p.valid && p.milliVolts == mvOf(1001) && p.samples == 2 && p.atMs == 1200);
    CHECK(e.valid && e.milliVolts == mvOf(2000) && e.samples == 2);
    CHECK(simAdc().readTimeouts.back() == 200);

    // A window with nothing for a channel: not valid any more.
    f.clear();
    SimAdc::put(f, 0, 5, 1000);
    simAdc().frames.push_back(f);
    simRtos().ticks = 1300;
    adc.pump(200);
    simRtos().ticks = 1400;
    adc.pump(200);
    CHECK(!ph->read().valid && ph->read().atMs == 1400);
    CHECK(ec->read().valid && ec->read().milliVolts == mvOf(1000));

    // A frame longer than one read: the rest comes on the next read.
    f.clear();
    for (int i = 0; i < 100; ++i) SimAdc::put(f, 0, 4, 3000);   // 400 bytes, frames are 256
    simAdc().frames.push_back(f);
    CHECK(adc.pump(200) && adc.pump(200));
    simRtos().ticks = 1600;
    adc.pump(200);
    CHECK(ph->read().valid && ph->read().samples == 100 && ph->read().milliVolts == mvOf(3000));

    // A read that fails is counted, and the windows still close.
    simAdc().failRead = ESP_ERR_INVALID_STATE;
    simRtos().ticks = 1800;
    CHECK(!adc.pump(200));
    CHECK(adc.readErrors() == 1);
    CHECK(!ph->read().valid);
}

static void testBeginFailures() {
    fresh();
    EspIdfAdcScanner::Config c;
    c.frameBytes = 250;                                     // not whole conversions
    EspIdfAdcScanner a(c);
    a.addChannel(ADC_CHANNEL_0);
    CHECK(a.begin() == ESP_ERR_INVALID_ARG);
    fresh();
    simCali().failCreate = ESP_ERR_NOT_SUPPORTED;
    EspIdfAdcScanner b((EspIdfAdcScanner::Config()));
    b.addChannel(ADC_CHANNEL_0);
    CHECK(b.begin() == ESP_ERR_NOT_SUPPORTED && simAdc().handles.empty());
    CHECK(!b.pump(0));
    fresh();
    simAdc().failConfig = ESP_ERR_INVALID_ARG;
    EspIdfAdcScanner d((EspIdfAdcScanner::Config()));
    d.addChannel(ADC_CHANNEL_0);
    CHECK(d.begin() == ESP_ERR_INVALID_ARG && simRtos().tasks.empty());
    fresh();
    simRtos().failTaskCreate = true;
    EspIdfAdcScanner e((EspIdfAdcScanner::Config()));
    e.addChannel(ADC_CHANNEL_0);
    CHECK(e.begin() == ESP_ERR_NO_MEM);
}

int main() {
    testBegin();
    testAveraging();
    testBeginFailures();
    fresh();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
