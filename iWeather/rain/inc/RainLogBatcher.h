/*
 * RainLogBatcher.h
 *
 *  Decides when the logger writes: tips (stamped on the free running ms
 *  count) wait in RAM until flushTips of them are waiting, or the oldest
 *  has waited maxAgeMs, whichever is first. A power cut loses at most
 *  that much of the log (the tip total is kept apart).
 *
 *      rain::LogBatcher<64> b(32, 60000);
 *      b.add(stamp);                       // as stamps arrive
 *      if (b.due(now)) { ...write b.stamp(0..b.count()-1)...; b.take(written); }
 *      sleep at most b.waitMs(now)
 *
 *  If the time isn't known, or the store fails, the tips stay; failed()
 *  holds off the next try retryMs. When N are waiting, more are refused
 *  and counted (lost()): only the log loses them, never the total.
 *
 *  Pure logic, one thread.
 */

#ifndef RAIN_LOG_BATCHER_H_
#define RAIN_LOG_BATCHER_H_

#include <stddef.h>
#include <stdint.h>

namespace rain {

template <size_t N>
class LogBatcher {
public:
	LogBatcher(uint16_t flushTips = 32, uint32_t maxAgeMs = 60000, uint32_t idleMs = 60000, uint32_t retryMs = 5000)
		: _flushTips(flushTips < N ? flushTips : (uint16_t)N), _maxAgeMs(maxAgeMs), _idleMs(idleMs), _retryMs(retryMs) {}

	bool add(uint32_t stampMs) {
		if (_count >= N) { ++_lost; return false; }
		_s[(_head + _count) % N] = stampMs;
		++_count;
		return true;
	}

	size_t count() const { return _count; }
	uint32_t stamp(size_t i) const { return _s[(_head + i) % N]; }
	uint32_t lost() const { return _lost; }

	// Time to write.
	bool due(uint32_t nowMs) const {
		if (_count == 0) return false;
		if (_holding && (int32_t)(nowMs - _retryAt) < 0) return false;
		return _count >= _flushTips || nowMs - stamp(0) >= _maxAgeMs;
	}

	// How long the task may wait for more tips before calling due() again.
	uint32_t waitMs(uint32_t nowMs) const {
		if (_count == 0) return _idleMs;
		if (_holding) {
			const int32_t r = (int32_t)(_retryAt - nowMs);
			return r > 0 ? (uint32_t)r : 0;
		}
		if (_count >= _flushTips) return 0;
		const uint32_t age = nowMs - stamp(0);
		return age >= _maxAgeMs ? 0 : _maxAgeMs - age;
	}

	// The first n were written.
	void take(size_t n) {
		if (n > _count) n = _count;
		_head = (_head + n) % N;
		_count -= n;
		_holding = false;
	}

	// Couldn't write (no time yet, or the store failed): wait retryMs.
	void failed(uint32_t nowMs) {
		_holding = true;
		_retryAt = nowMs + _retryMs;
	}

private:
	const uint16_t _flushTips;
	const uint32_t _maxAgeMs, _idleMs, _retryMs;
	uint32_t _s[N];
	size_t _head = 0, _count = 0;
	uint32_t _lost = 0;
	bool _holding = false;
	uint32_t _retryAt = 0;
};

} // namespace rain

#endif /* RAIN_LOG_BATCHER_H_ */
