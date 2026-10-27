/*
 * RainReportScheduler.h
 *
 *  When the node sends a report: at once when it starts and at the first
 *  tip after a dry spell (the gateway hears a storm begin), every
 *  rainingMs (60 s) while it rains, and every dryMs (15 min) otherwise,
 *  as a heartbeat. It counts as raining until rainingWindowMs (15 min)
 *  after the last tip, which is also when the rain rate reaches 0.
 *
 *      rain::ReportScheduler s;
 *      if (s.due(now, tips.total())) { ...send...; s.sent(now, tips.total()); }
 *      sleep at most s.waitMs(now), and wake on a tip
 *
 *  The task should also be woken by a tip (a notification from the reed
 *  switch's interrupt), so the first tip of a storm is reported at once
 *  rather than at the end of a 15 minute sleep.
 *
 *  Pure logic, one thread. A report that couldn't be queued (the mesh
 *  node's queue full) isn't sent(): due() stays true.
 */

#ifndef RAIN_REPORT_SCHEDULER_H_
#define RAIN_REPORT_SCHEDULER_H_

#include <stdint.h>

namespace rain {

class ReportScheduler {
public:
	ReportScheduler(uint32_t rainingMs = 60000, uint32_t dryMs = 900000, uint32_t rainingWindowMs = 900000)
		: _rainingMs(rainingMs), _dryMs(dryMs), _windowMs(rainingWindowMs) {}

	bool due(uint32_t nowMs, uint32_t total) {
		see(nowMs, total);
		if (!_sentOnce) return true;
		if (total != _sentTotal && _dryAtSend) return true;        // a storm begins
		return nowMs - _sentMs >= interval(nowMs);
	}

	void sent(uint32_t nowMs, uint32_t total) {
		see(nowMs, total);
		_sentOnce = true;
		_sentMs = nowMs;
		_sentTotal = total;
		_dryAtSend = !raining(nowMs);
	}

	bool raining(uint32_t nowMs) const { return _haveChange && nowMs - _changeMs < _windowMs; }

	uint32_t waitMs(uint32_t nowMs) const {
		if (!_sentOnce) return 0;
		const uint32_t since = nowMs - _sentMs;
		const uint32_t iv = interval(nowMs);
		return since >= iv ? 0 : iv - since;
	}

private:
	void see(uint32_t nowMs, uint32_t total) {
		if (!_haveSeen) { _haveSeen = true; _seenTotal = total; return; }
		if (total != _seenTotal) { _seenTotal = total; _changeMs = nowMs; _haveChange = true; }
		else if (_haveChange && nowMs - _changeMs >= _windowMs) _haveChange = false;   // before the ms count can wrap back
	}
	uint32_t interval(uint32_t nowMs) const { return raining(nowMs) ? _rainingMs : _dryMs; }

	const uint32_t _rainingMs, _dryMs, _windowMs;
	bool _sentOnce = false, _haveSeen = false, _haveChange = false, _dryAtSend = true;
	uint32_t _sentMs = 0, _sentTotal = 0, _seenTotal = 0, _changeMs = 0;
};

} // namespace rain

#endif /* RAIN_REPORT_SCHEDULER_H_ */
