#include "RainAccumulator.h"

namespace rain {

int32_t RainAccumulator::localDay(uint32_t utcSec) const {
	const int64_t local = (int64_t)utcSec + offset(utcSec);
	// floor division (local can be negative only before 1970)
	return (int32_t)(local >= 0 ? local / 86400 : (local - 86399) / 86400);
}

void RainAccumulator::ingest(uint32_t total, uint32_t utcSec) {
	++_reports;
	const int32_t day = localDay(utcSec);
	if (!_haveLast || utcSec < _lastSec) {
		// The first report, or the gateway's clock went back: start over
		// from this total, with nothing counted for it.
		_haveLast = true;
		_lastTotal = total;
		_lastSec = utcSec;
		if (!_haveDay || day != _day) { _day = day; _dayTips = 0; _haveDay = true; _dayBroken = true; }
		_hourBroken = true;
		_hourBrokenUntil = utcSec + 3600u;
		return;
	}
	const uint32_t gap = utcSec - _lastSec;
	const int32_t prevDay = localDay(_lastSec);
	uint32_t delta = total - _lastTotal;
	if (total < _lastTotal || delta > _maxJump) { ++_resets; delta = 0; }
	_lastTotal = total;
	_lastSec = utcSec;

	if (!_haveDay || day != _day) {
		_day = day;
		_dayTips = 0;
		_haveDay = true;
		_dayBroken = false;
	}

	if (gap > _maxGapSec) {
		++_gaps;
		_hourBroken = true;
		_hourBrokenUntil = utcSec + 3600u;
		if (prevDay == day) _dayTips += delta;      // still today's, just not placed in time
		else _dayBroken = true;                     // can't split it across midnight
		return;
	}

	_dayTips += delta;
	if (delta == 0) return;
	const uint32_t minute = utcSec / 60u;
	const uint8_t i = (uint8_t)(minute % kBins);
	if (_binMinute[i] != minute) { _binMinute[i] = minute; _bin[i] = 0; }
	const uint32_t sum = (uint32_t)_bin[i] + delta;
	_bin[i] = sum > 0xFFFFu ? 0xFFFFu : (uint16_t)sum;
}

uint32_t RainAccumulator::lastHourTips(uint32_t utcSec) const {
	const uint32_t now = utcSec / 60u;
	uint32_t n = 0;
	for (uint8_t i = 0; i < kBins; ++i) {
		const uint32_t m = _binMinute[i];
		if (_bin[i] && m <= now && now - m < kBins) n += _bin[i];
	}
	return n;
}

uint32_t RainAccumulator::todayTips(uint32_t utcSec) const {
	return _haveDay && localDay(utcSec) == _day ? _dayTips : 0;
}

bool RainAccumulator::hourValid(uint32_t utcSec) const {
	if (!fresh(utcSec, _maxGapSec)) return false;
	return !_hourBroken || (int32_t)(utcSec - _hourBrokenUntil) >= 0;
}

bool RainAccumulator::dayValid(uint32_t utcSec) const {
	if (!fresh(utcSec, _maxGapSec)) return false;
	return _haveDay && localDay(utcSec) == _day && !_dayBroken;
}

} // namespace rain
