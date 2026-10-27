/*
 * RainTipCounter.h
 *
 *  The tipping bucket's reed switch, counted in its interrupt. Each tip
 *  closes the switch once as the magnet in the bucket's keel passes it
 *  (Claude-WX rain_gauge: 0.01" a tip on an 8" orifice). The contact
 *  bounces, so an edge is a tip only if it comes lockoutMs or more after
 *  the last tip; the others are counted as bounces (a rising count says
 *  the switch is wearing out or the magnet has moved).
 *
 *      static rain::TipCounter tips(100);       // 100 ms lockout
 *      tips.seed(savedTotal);                   // before the interrupt is on
 *      // EXTI on the falling edge (switch to GND, internal pull-up):
 *      if (tips.onEdge(nowMs)) ... a tip at nowMs
 *
 *  100 ms is short enough: even 30 in/hr is one tip every 1.2 s. The
 *  lockout runs from the tip, so a closure that bounces again as it
 *  opens (within the lockout) still counts once.
 *
 *  total() never goes back (it wraps after 2^32 tips, 42 million inches):
 *  it is what the node reports, and the gateway works in differences of
 *  it, so a lost report loses nothing. Seed it at start-up from wherever
 *  it was kept (the log's total file, an RTC backup register).
 *
 *  The interrupt writes; any thread reads. Every field is a 32-bit
 *  atomic, so a reader never sees half a value; reading two fields may
 *  mix two tips (rate() allows for it). minIntervalTake() swaps the
 *  shortest interval out, so peaks between reports are never lost.
 */

#ifndef RAIN_TIP_COUNTER_H_
#define RAIN_TIP_COUNTER_H_

#include <stdint.h>
#include <atomic>

namespace rain {

class TipCounter {
public:
	static const uint32_t kNoInterval = 0xFFFFFFFFu;

	explicit TipCounter(uint32_t lockoutMs = 100) : _lockoutMs(lockoutMs) {}

	// Before the interrupt is enabled.
	void seed(uint32_t total) { _total.store(total, std::memory_order_relaxed); }

	// From the interrupt (or one thread only). True if it was a tip.
	bool onEdge(uint32_t nowMs) {
		if (_haveTip && nowMs - _lastTipMs < _lockoutMs) {
			_bounces.store(_bounces.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
			return false;
		}
		if (_haveTip) {
			const uint32_t iv = nowMs - _lastTipMs;
			_interval.store(iv, std::memory_order_relaxed);
			if (iv < _minInterval.load(std::memory_order_relaxed))
				_minInterval.store(iv, std::memory_order_relaxed);
		}
		_lastTipMs = nowMs;
		_haveTip = true;
		_lastTipShared.store(nowMs, std::memory_order_relaxed);
		_total.store(_total.load(std::memory_order_relaxed) + 1, std::memory_order_release);
		return true;
	}

	uint32_t total() const { return _total.load(std::memory_order_acquire); }
	uint32_t bounces() const { return _bounces.load(std::memory_order_relaxed); }

	// The time of the last tip (valid once total() has moved since the
	// seed; check with tipsSince()).
	uint32_t lastTipMs() const { return _lastTipShared.load(std::memory_order_relaxed); }
	// The time between the last two tips, or kNoInterval before there
	// were two.
	uint32_t lastIntervalMs() const { return _interval.load(std::memory_order_relaxed); }

	// The shortest interval since the last call (kNoInterval if none),
	// restarted. For the peak rate between reports.
	uint32_t minIntervalTake() { return _minInterval.exchange(kNoInterval, std::memory_order_relaxed); }

private:
	const uint32_t _lockoutMs;
	// Interrupt only.
	uint32_t _lastTipMs = 0;
	bool     _haveTip = false;
	// Shared.
	std::atomic<uint32_t> _total{0};
	std::atomic<uint32_t> _bounces{0};
	std::atomic<uint32_t> _lastTipShared{0};
	std::atomic<uint32_t> _interval{kNoInterval};
	std::atomic<uint32_t> _minInterval{kNoInterval};
};

} // namespace rain

#endif /* RAIN_TIP_COUNTER_H_ */
