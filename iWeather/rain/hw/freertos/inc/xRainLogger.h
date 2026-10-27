/*
 * xRainLogger.h
 *
 *  The rain gauge's interrupt and its logger task, on native FreeRTOS
 *  (a stream buffer: CMSIS-RTOS2 has none), as xdavis is.
 *
 *    reed switch (EXTI) -> edgeFromISR(): debounce (TipCounter), stamp
 *        with the tick, 4 bytes into the stream buffer
 *    logger task -> step(): takes stamps into a LogBatcher; when 32 are
 *        waiting or the oldest is 60 s old, turns them into UTC
 *        (TimeBase) and appends them to the month's file (RainLogWriter),
 *        then saves the tip total
 *
 *      static LittleFsRainStore store(fs);
 *      static rain::TimeBase timeBase;              // set from the DS3231, and time syncs
 *      static rain::xRainLogger<> logger(store, timeBase, rain::xRainLoggerConfig());
 *      uint32_t total = 0; rain::loadTotal(store, &total);  // after fs.mount()
 *      logger.begin(total);                         // before the EXTI is enabled
 *      logger.start("rain", 512, tskIDLE_PRIORITY + 1);
 *      // in HAL_GPIO_EXTI_Callback(RAIN_Pin):
 *      BaseType_t woken = pdFALSE; logger.edgeFromISR(&woken); portYIELD_FROM_ISR(woken);
 *
 *  The stream buffer's trigger level is flushTips stamps, so the task
 *  isn't woken for every tip; it wakes when that many have arrived, when
 *  the oldest waiting tip is due, or after idleMs (60 s) in any case:
 *  every wait has a timeout, and Config::onLoop runs each pass (a
 *  watchdog check-in). A tip is in the log within maxAgeMs of falling.
 *  Config::onTipFromISR runs for each tip in the interrupt: wake the
 *  report task with it, so a storm's first tip is reported at once.
 *
 *  xStreamBufferReceive() waits on the task's notification (index 0, as
 *  FreeRTOS V10.5.1's stream_buffer.c does): don't notify the logger task
 *  for anything else.
 *
 *  Stamps are the FreeRTOS tick in ms: configTICK_RATE_HZ must be 1000
 *  (as the drivers' CMSIS-RTOS2 use already assumes on the STM32).
 *
 *  What can be lost, and where it shows: a full stream buffer (the task
 *  stalled) drops stamps in the interrupt (streamFull()); a full batch
 *  (no time for a long while, or the store failing) refuses stamps
 *  (batchLost()). Either way the tip total still counts them, and the
 *  report's flags tell the gateway. The store's own counts are
 *  writer().stats().
 *
 *  Only the logger task touches the store. To read the log (a dump over
 *  the serial port, say), do it from this task between batches: the
 *  writer closes the month's file after each one.
 */

#ifndef X_RAIN_LOGGER_H_
#define X_RAIN_LOGGER_H_

#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include "FreeRTOS.h"
#include "task.h"
#include "stream_buffer.h"
#include "RainTipCounter.h"
#include "RainTimeBase.h"
#include "RainLog.h"
#include "RainLogBatcher.h"

namespace rain {

struct xRainLoggerConfig {
	uint32_t lockoutMs = 100;      // debounce
	uint16_t flushTips = 32;
	uint32_t maxAgeMs = 60000;
	uint32_t idleMs = 60000;       // longest wait with nothing to do
	uint32_t retryMs = 5000;       // after a failed write, or with no time yet
	uint16_t tipUm = kTipMicrometres;
	void (*onTipFromISR)(void* ctx, BaseType_t* woken) = nullptr;
	void (*onLoop)(void* ctx) = nullptr;
	void* ctx = nullptr;
};

template <size_t N = 64>
class xRainLogger {
public:
	xRainLogger(iRainStore& store, TimeBase& time, const xRainLoggerConfig& cfg)
		: _cfg(cfg), _store(store), _time(time), _tips(cfg.lockoutMs),
		  _writer(store, cfg.tipUm), _batch(cfg.flushTips, cfg.maxAgeMs, cfg.idleMs, cfg.retryMs) {}

	// The stream buffer, and the total to count on from. Before the
	// interrupt is enabled.
	bool begin(uint32_t seedTotal) {
		_tips.seed(seedTotal);
		_savedTotal = seedTotal;
		const size_t trig = (size_t)(_cfg.flushTips < N ? _cfg.flushTips : N) * 4u;
		_sb = xStreamBufferCreate(N * 4u, trig ? trig : 4u);
		return _sb != nullptr;
	}

	bool start(const char* name, uint16_t stackWords, UBaseType_t prio) {
		return _sb && xTaskCreate(&xRainLogger::task, name, stackWords, this, prio, &_task) == pdPASS;
	}

	// The reed switch's falling edge.
	void edgeFromISR(BaseType_t* woken) {
		const uint32_t now = (uint32_t)(xTaskGetTickCountFromISR() * portTICK_PERIOD_MS);
		if (!_tips.onEdge(now)) return;
		// Only this interrupt writes, so the room seen stays at least that:
		// a stamp goes in whole or not at all.
		if (_sb && xStreamBufferSpacesAvailable(_sb) >= 4u) xStreamBufferSendFromISR(_sb, &now, 4u, woken);
		else _streamFull.store(_streamFull.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
		if (_cfg.onTipFromISR) _cfg.onTipFromISR(_cfg.ctx, woken);
	}

	// One pass of the task: wait for stamps (never longer than the batch
	// allows), take them, write if due. Public for the test.
	void step() {
		const uint32_t start = nowMs();
		uint32_t wait = _batch.waitMs(start);
		if (wait == 0 && !_batch.due(start)) wait = 1;    // never spin, whatever the batch says
		const size_t room = N - _batch.count();
		if (room == 0) {
			vTaskDelay(pdMS_TO_TICKS(wait ? wait : 1));
		} else {
			const size_t got = xStreamBufferReceive(_sb, _rx, room * 4u, pdMS_TO_TICKS(wait)) / 4u;
			for (size_t i = 0; i < got; ++i) _batch.add(_rx[i]);
		}
		const uint32_t now = nowMs();
		if (_batch.due(now)) flush(now);
		if (_cfg.onLoop) _cfg.onLoop(_cfg.ctx);
	}

	TipCounter& tips() { return _tips; }
	const TipCounter& tips() const { return _tips; }
	const RainLogWriter& writer() const { return _writer; }
	uint32_t streamFull() const { return _streamFull.load(std::memory_order_relaxed); }
	uint32_t batchLost() const { return _batch.lost(); }
	size_t   waiting() const { return _batch.count(); }
	bool     storeFailing() const { return _storeFailing; }
	uint32_t savedTotal() const { return _savedTotal; }

private:
	static void task(void* arg) {
		xRainLogger* self = static_cast<xRainLogger*>(arg);
		for (;;) self->step();
	}

	static uint32_t nowMs() { return (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS); }

	void flush(uint32_t now) {
		const size_t n = _batch.count();
		size_t ok = 0;
		if (_time.valid()) {
			size_t k = 0;
			while (k < n && _time.toUtc(_batch.stamp(k), &_utc[k])) ++k;
			ok = k ? _writer.write(_utc, k) : 0;
			_storeFailing = ok < k;
		}
		_batch.take(ok);
		if (ok < n) _batch.failed(now);
		const uint32_t total = _tips.total();
		if (total != _savedTotal && saveTotal(_store, total)) _savedTotal = total;
	}

	const xRainLoggerConfig _cfg;
	iRainStore& _store;
	TimeBase& _time;
	TipCounter _tips;
	RainLogWriter _writer;
	LogBatcher<N> _batch;
	StreamBufferHandle_t _sb = nullptr;
	TaskHandle_t _task = nullptr;
	std::atomic<uint32_t> _streamFull{0};
	uint32_t _rx[N];
	uint64_t _utc[N];
	uint32_t _savedTotal = 0;
	bool _storeFailing = false;
};

} // namespace rain

#endif /* X_RAIN_LOGGER_H_ */
