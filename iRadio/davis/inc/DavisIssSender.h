/*
 * DavisIssSender.h
 *
 *  A simulated Davis ISS on the air: IssTransmitter's packets sent on
 *  its hop table at the station's interval, (41 + id) / 16 s, through a
 *  radio that can prepare a packet ahead and send it on a command (the
 *  SPIRIT1's spirit1<>):
 *
 *    bool ready();                                  // takes a load()
 *    bool load(uint32_t hz, const uint8_t*, uint8_t len);
 *    bool armed();                                  // takes a fire()
 *    bool fire();
 *    bool unload();                                 // drops a loaded packet
 *
 *  Time is a free running counter (an iClock: the STM32 RTC on the
 *  LSE crystal, 16384 ticks a second, say; the interval is whole in any
 *  multiple of 16). A packet is loaded loadLeadMs before it is due (the
 *  frequency change and its VCO calibration, the FIFO), and fired the
 *  first poll() at or after its time: the jitter is how often poll() runs,
 *  and it doesn't add up (each time is the last time plus the interval,
 *  not the moment it went). One not sent by half an interval late (the
 *  radio failed or restarting) is skipped and counted; the station hops
 *  on anyway, as a real one keeps its schedule.
 *
 *  The frame given to the radio is buildAirFrame(raw, leadBits): the
 *  radio adds its own preamble and sync word before it (the SPIRIT1's
 *  basic packet: 1 byte each, the sync 0xFF), so what goes out is about
 *  the 18 bits of '1', the 0xAA preamble and 0xCB 0x89 that VPTools'
 *  AnemometerTX sends (DavisIss.h).
 *
 *  Pure logic, no RTOS: call poll() from the loop or a thread, and sleep
 *  for what it returns.
 */
#ifndef DAVISISSSENDER_H_
#define DAVISISSSENDER_H_

#include <stdint.h>
#include "DavisIss.h"

namespace DAVIS {

template <typename TRadio>
class IssSender {
public:
	static constexpr uint8_t kFrameCap = 24;

	struct Stats {
		uint32_t sent;       // fired on time
		uint32_t skipped;    // not fired by half an interval late
		uint32_t loadFails;  // load() refused
		uint32_t maxLateTicks;
	};

	// radio and tx must outlive this. leadBits: the '1' bits before the
	// 0xAA preamble in the frame (10 with the SPIRIT1's 8 bit sync of 1s).
	IssSender(TRadio& radio, IssTransmitter& tx, uint32_t ticksPerSecond, uint8_t leadBits = 10, uint32_t loadLeadMs = 20)
		: _radio(radio), _tx(tx), _tps(ticksPerSecond), _leadBits(leadBits) {
		_lead = (uint32_t)(((uint64_t)loadLeadMs * ticksPerSecond + 999u) / 1000u);
		_sensors = issNoSensors();
		_stats = Stats{0, 0, 0, 0};
	}

	// The first packet goes firstDelayTicks from now; the interval is the
	// transmitter's station's (begin() it first).
	void begin(uint32_t nowTicks, uint32_t firstDelayTicks) {
		_interval = intervalTicks(_tx.id(), _tps);
		_next = nowTicks + firstDelayTicks;
		_loaded = false;
		_running = true;
	}
	void stop() { _running = false; }

	// What the station measures from now on (copied; the next packet loaded uses it).
	void setSensors(const IssSensors& s) { _sensors = s; }

	// Returns ticks until it next needs to run (at most a 16th of an
	// interval): the caller may sleep that long, less is fine.
	uint32_t poll(uint32_t nowTicks) {
		if (!_running) return _interval;
		const int32_t toDue = (int32_t)(_next - nowTicks);

		if (toDue <= -(int32_t)(_interval / 2)) {   // gave up on this one
			++_stats.skipped;
			if (!_loaded) _tx.next(_sensors, _raw, &_channel);   // the station hops on regardless
			else _radio.unload();
			_loaded = false;
			_next += _interval;
			return 0;
		}
		if (!_loaded && toDue <= (int32_t)_lead && _radio.ready()) {
			_tx.next(_sensors, _raw, &_channel);
			_frameLen = buildAirFrame(_raw, _leadBits, _frame, kFrameCap);
			_hz = channelHz(_tx.band(), _channel);
			if (_frameLen && _radio.load(_hz, _frame, _frameLen)) {
				_loaded = true;
			} else {
				++_stats.loadFails;
				_loaded = false;
				_next += _interval;   // this packet is gone; keep the schedule
				return 0;
			}
		}
		if (_loaded && toDue <= 0 && _radio.armed() && _radio.fire()) {
			const uint32_t late = (uint32_t)(-toDue);
			if (late > _stats.maxLateTicks) _stats.maxLateTicks = late;
			++_stats.sent;
			_lastFired = _next;
			_lastChannel = _channel;
			_loaded = false;
			_next += _interval;
		}
		const int32_t wait = (int32_t)(_next - nowTicks) - (_loaded ? 0 : (int32_t)_lead);
		const uint32_t cap = _interval / 16;
		if (wait <= 0) return 0;
		return (uint32_t)wait < cap ? (uint32_t)wait : cap;
	}

	uint32_t nextDue() const { return _next; }
	uint32_t lastFired() const { return _lastFired; }      // the time it was due
	uint8_t lastChannel() const { return _lastChannel; }
	uint32_t interval() const { return _interval; }
	const uint8_t* lastRaw() const { return _raw; }
	const Stats& stats() const { return _stats; }

private:
	TRadio& _radio;
	IssTransmitter& _tx;
	uint32_t _tps;
	uint8_t _leadBits;
	uint32_t _interval = 0, _lead = 0;
	uint32_t _next = 0, _lastFired = 0;
	bool _running = false, _loaded = false;
	IssSensors _sensors;
	uint8_t _raw[kPacketLen];
	uint8_t _frame[kFrameCap];
	uint8_t _frameLen = 0;
	uint8_t _channel = 0, _lastChannel = 0;
	uint32_t _hz = 0;
	Stats _stats;
};

} /* namespace DAVIS */

#endif /* DAVISISSSENDER_H_ */
