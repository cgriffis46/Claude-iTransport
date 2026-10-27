/*
 * RainTimeBase.h
 *
 *  UTC for times taken from a free running millisecond count (the tick
 *  an interrupt can read: FreeRTOS's tick, HAL_GetTick()). Tips are
 *  stamped with that count in the interrupt; the logger turns them into
 *  UTC when it writes them, so a tip that comes before the time is known
 *  keeps its place and is dated once it is.
 *
 *      rain::TimeBase tb;
 *      tb.set(rtcUnixSeconds * 1000ull, tickMsWhenRead);   // from the external RTC
 *      tb.set(gatewayUtcMs, tickMsWhenHeard);               // a time sync, if it moved
 *      uint64_t utc; if (tb.toUtc(stampMs, &utc)) ...
 *
 *  A stamp within 24.8 days (2^31 ms) either side of the anchor converts
 *  correctly across the count's wrap. Set from one thread, read from any:
 *  a sequence count (odd while writing) lets a reader see a whole anchor
 *  or try again, as EspIdfAdcScanner publishes its readings. A reader
 *  that keeps finding it mid-write gives up after a few tries and says
 *  no (never spins without end).
 *
 *  The count's drift against the RTC (a crystal against an RC, maybe 1%
 *  without calibration on an L432's MSI: general knowledge) adds up
 *  between anchors: re-anchor from the RTC every few minutes.
 */

#ifndef RAIN_TIME_BASE_H_
#define RAIN_TIME_BASE_H_

#include <stdint.h>
#include <atomic>

namespace rain {

class TimeBase {
public:
	void set(uint64_t utcMs, uint32_t atMs) {
		const uint32_t s = _seq.load(std::memory_order_relaxed);
		_seq.store(s + 1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		_utcLo.store((uint32_t)utcMs, std::memory_order_relaxed);
		_utcHi.store((uint32_t)(utcMs >> 32), std::memory_order_relaxed);
		_at.store(atMs, std::memory_order_relaxed);
		_valid.store(1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		_seq.store(s + 2, std::memory_order_release);
	}

	void invalidate() {
		const uint32_t s = _seq.load(std::memory_order_relaxed);
		_seq.store(s + 1, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		_valid.store(0, std::memory_order_relaxed);
		std::atomic_thread_fence(std::memory_order_release);
		_seq.store(s + 2, std::memory_order_release);
	}

	bool valid() const {
		uint64_t u; uint32_t a;
		return anchor(&u, &a);
	}

	// stampMs on the free running count, as UTC ms. False before set(),
	// or if the stamp would fall before 1970.
	bool toUtc(uint32_t stampMs, uint64_t* utcMs) const {
		uint64_t u; uint32_t a;
		if (!anchor(&u, &a)) return false;
		const int32_t d = (int32_t)(stampMs - a);
		if (d < 0 && (uint64_t)(-(int64_t)d) > u) return false;
		*utcMs = (uint64_t)((int64_t)u + d);
		return true;
	}

	// The anchor itself.
	bool anchor(uint64_t* utcMs, uint32_t* atMs) const {
		for (int tries = 0; tries < 8; ++tries) {
			const uint32_t s0 = _seq.load(std::memory_order_acquire);
			if (s0 & 1u) continue;
			const uint32_t lo = _utcLo.load(std::memory_order_relaxed);
			const uint32_t hi = _utcHi.load(std::memory_order_relaxed);
			const uint32_t at = _at.load(std::memory_order_relaxed);
			const uint32_t v = _valid.load(std::memory_order_relaxed);
			std::atomic_thread_fence(std::memory_order_acquire);
			if (_seq.load(std::memory_order_relaxed) != s0) continue;
			if (!v) return false;
			*utcMs = ((uint64_t)hi << 32) | lo;
			*atMs = at;
			return true;
		}
		return false;
	}

private:
	std::atomic<uint32_t> _seq{0};
	std::atomic<uint32_t> _utcLo{0}, _utcHi{0}, _at{0}, _valid{0};
};

} // namespace rain

#endif /* RAIN_TIME_BASE_H_ */
