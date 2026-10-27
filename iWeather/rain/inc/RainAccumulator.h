/*
 * RainAccumulator.h
 *
 *  The gateway's side: a node's tip totals, as heard, turned into the
 *  figures a weather service wants: rain in the last 60 minutes and
 *  since local midnight (Weather Underground's rainin and dailyrainin,
 *  in hundredths of an inch since a tip is 0.01").
 *
 *  WU's PWS upload protocol (support.weather.com, "PWS Upload Protocol";
 *  the page itself couldn't be reached from here) as openHAB's
 *  wundergroundupdatereceiver, which cites it, and pywws describe it:
 *  rainin "rain over the past hour", dailyrainin "rain since the start of
 *  the day", both inches; a GET to
 *  https://rtupdate.wunderground.com/weatherstation/updateweatherstation.php
 *  (weatherstation.wunderground.com for past data) with ID, PASSWORD (the
 *  device's key, not the account password), action=updateraw, dateutc
 *  "YYYY-MM-DD HH:MM:SS" or "now", softwaretype; the reply is "success".
 *
 *      rain::RainAccumulator acc(-5 * 3600);       // or setOffsetFn() for daylight saving
 *      acc.ingest(report.total, gatewayUtcSeconds);
 *      if (acc.hourValid(now)) rainin = acc.lastHourTips(now) / 100.0;
 *      if (acc.dayValid(now))  dailyrainin = acc.todayTips(now) / 100.0;
 *
 *  Each report's new tips (its total less the last one) are put in the
 *  minute the report was heard, so the last hour is right to within one
 *  report interval (60 s while it rains). Lost reports lose nothing: the
 *  next total carries them. But after a silence longer than maxGapSec
 *  (30 min: the dry heartbeat is 15) the tips can't be placed in time:
 *  they count for the day if the silence began the same local day, the
 *  last hour is reported invalid for an hour, and a day the silence
 *  reaches into from the day before is reported invalid until midnight.
 *  Better to leave a figure out than to send a wrong one.
 *
 *  A total that goes back (the node lost its count) or jumps by more than
 *  maxJump tips (50") is taken as a new start: no rain is counted for it,
 *  and resets() goes up.
 *
 *  Times are the gateway's clock in Unix seconds (SNTP). Pure logic, one
 *  thread; ~500 bytes.
 */

#ifndef RAIN_ACCUMULATOR_H_
#define RAIN_ACCUMULATOR_H_

#include <stdint.h>

namespace rain {

class RainAccumulator {
public:
	// Local time less UTC, in seconds, at a UTC time (daylight saving included).
	typedef int32_t (*UtcOffsetFn)(uint32_t utcSec, void* ctx);

	static const uint8_t kBins = 60;            // one a minute

	explicit RainAccumulator(int32_t fixedOffsetSec = 0, uint32_t maxGapSec = 1800, uint32_t maxJump = 5000)
		: _fixedOffset(fixedOffsetSec), _maxGapSec(maxGapSec), _maxJump(maxJump) {}

	void setOffsetFn(UtcOffsetFn fn, void* ctx) { _offsetFn = fn; _offsetCtx = ctx; }

	void ingest(uint32_t total, uint32_t utcSec);

	// Tips in the 60 minutes ending in the minute holding utcSec.
	uint32_t lastHourTips(uint32_t utcSec) const;
	// Tips since local midnight.
	uint32_t todayTips(uint32_t utcSec) const;

	bool hourValid(uint32_t utcSec) const;
	bool dayValid(uint32_t utcSec) const;
	// A report heard within maxAgeSec.
	bool fresh(uint32_t utcSec, uint32_t maxAgeSec = 1800) const {
		return _haveLast && utcSec >= _lastSec && utcSec - _lastSec <= maxAgeSec;
	}

	uint32_t lastTotal() const { return _lastTotal; }
	uint32_t reports() const { return _reports; }
	uint32_t resets() const { return _resets; }
	uint32_t gaps() const { return _gaps; }

	int32_t localDay(uint32_t utcSec) const;

private:
	int32_t offset(uint32_t utcSec) const { return _offsetFn ? _offsetFn(utcSec, _offsetCtx) : _fixedOffset; }

	const int32_t  _fixedOffset;
	const uint32_t _maxGapSec, _maxJump;
	UtcOffsetFn _offsetFn = nullptr;
	void* _offsetCtx = nullptr;

	bool     _haveLast = false;
	uint32_t _lastTotal = 0, _lastSec = 0;
	uint32_t _binMinute[kBins] = {};
	uint16_t _bin[kBins] = {};
	int32_t  _day = 0;
	bool     _haveDay = false;
	uint32_t _dayTips = 0;
	bool     _dayBroken = false;            // a long silence reached into _day from the day before
	bool     _hourBroken = false;
	uint32_t _hourBrokenUntil = 0;
	uint32_t _reports = 0, _resets = 0, _gaps = 0;
};

} // namespace rain

#endif /* RAIN_ACCUMULATOR_H_ */
