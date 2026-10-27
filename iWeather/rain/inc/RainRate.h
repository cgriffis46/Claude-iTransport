/*
 * RainRate.h
 *
 *  Rain rate from the time between tips, in hundredths of an inch an
 *  hour (one tip is 0.01", so the rate is 3,600,000 / the interval in
 *  ms). As Davis consoles do it (general knowledge, not from a Davis
 *  document): once the time since the last tip is longer than the last
 *  interval, that time is used instead, so the rate falls away when the
 *  rain stops; after zeroAfterMs (15 minutes) with no tip it is 0. The
 *  first tip of a storm gives no rate: it needs a second one.
 *
 *  Pure functions; the times come from a TipCounter.
 */

#ifndef RAIN_RATE_H_
#define RAIN_RATE_H_

#include <stdint.h>
#include "RainTipCounter.h"

namespace rain {

static const uint32_t kRateZeroAfterMs = 15u * 60u * 1000u;
static const uint32_t kMsPerHour = 3600000u;

// One interval as a rate, 0.01 in/hr, 0 for none, clamped to 65535.
inline uint16_t rateFromInterval(uint32_t intervalMs, uint32_t zeroAfterMs = kRateZeroAfterMs) {
	if (intervalMs == TipCounter::kNoInterval || intervalMs == 0 || intervalMs > zeroAfterMs) return 0;
	const uint32_t r = kMsPerHour / intervalMs;
	return r > 0xFFFFu ? 0xFFFFu : (uint16_t)r;
}

// The rate now. sinceLastMs: now - the last tip; lastIntervalMs: the
// interval that ended at it.
inline uint16_t rateNow(uint32_t lastIntervalMs, uint32_t sinceLastMs, uint32_t zeroAfterMs = kRateZeroAfterMs) {
	if (lastIntervalMs == TipCounter::kNoInterval || sinceLastMs > zeroAfterMs) return 0;
	return rateFromInterval(sinceLastMs > lastIntervalMs ? sinceLastMs : lastIntervalMs, zeroAfterMs);
}

// The same, read from a counter. The interrupt may land between the two
// reads; a last tip later than nowMs (by the wrap) is taken as just now.
inline uint16_t rateNow(const TipCounter& c, uint32_t nowMs, uint32_t zeroAfterMs = kRateZeroAfterMs) {
	const uint32_t iv = c.lastIntervalMs();
	uint32_t since = nowMs - c.lastTipMs();
	if (since > 0x80000000u) since = 0;
	return rateNow(iv, since, zeroAfterMs);
}

} // namespace rain

#endif /* RAIN_RATE_H_ */
