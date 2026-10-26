/*
 * davis_sx1276.tpp
 *
 *  Member definitions of davis_sx1276<TTransport>. Included at the end of
 *  inc/davis_sx1276.h; not compiled on its own.
 *
 *  The schedule, settings, clock and packet handling are davis_rfm69's;
 *  the chip's side (startup, configuration, calibration, flags, signal)
 *  is the SX1276's in FSK mode.
 */

#include "../inc/davis_sx1276.h"

namespace DAVIS {

namespace sx1276_detail {
template <typename T> inline void addressBit(T& t, std::true_type) {
	t.setAddressBit(SPITransport::AddressBit::WriteHigh);
}
template <typename T> inline void addressBit(T&, std::false_type) {}

// With interrupts wired, the flags are still read this often, in case an
// edge was missed.
static const uint32_t kBackstopMs = 100;
} // namespace sx1276_detail

namespace fsk = sx1276::fsk;

template <typename TTransport>
template <typename... TArgs>
davis_sx1276<TTransport>::davis_sx1276(const davis_sx1276_param_t& p, TArgs&&... transportArgs)
	: Base(dsx_init, dsx_error, kBusTimeoutMs, std::forward<TArgs>(transportArgs)...),
	  param(p) {
	sx1276_detail::addressBit(static_cast<TTransport&>(*this), std::is_base_of<SPITransport, TTransport>());
	if (param.poll_ms == 0) param.poll_ms = 1;
	active_wanted = param.active_stations;
	new_band = param.band;
}

// ---- settings (as davis_rfm69) ----

template <typename TTransport>
void davis_sx1276<TTransport>::setStationActive(uint8_t id, bool active) {
	const uint8_t bit = (uint8_t)(1u << (id & 7));
	if (active) active_wanted |= bit; else active_wanted &= (uint8_t)~bit;
	active_changes |= bit;
}

template <typename TTransport>
void davis_sx1276<TTransport>::setBand(davis_band_t band) {
	new_band = band;
	band_pending = true;
}

template <typename TTransport>
void davis_sx1276<TTransport>::resync() {
	resync_pending = true;
}

template <typename TTransport>
void davis_sx1276<TTransport>::setClock(iClock* clock) {
	clock_ = clock;
	clock_changed = true;
}

// Now, in the schedule's ticks; a clock that was set is caught here and
// the schedule moved with it (see davis_rfm69::clockNow()).
template <typename TTransport>
uint32_t davis_sx1276<TTransport>::clockNow(uint32_t nowMs) {
	if (clock_ == nullptr) return nowMs * 16u;
	const uint32_t t = clock_->now();
	if (have_last_time && schedule_started && !clock_changed) {
		const uint32_t tps = clock_->ticksPerSecond();
		const int64_t expected = (int64_t)(int32_t)(nowMs - last_ms) * tps / 1000;
		const int64_t moved = (int32_t)(t - last_ticks);
		const int64_t step = moved - expected;
		if (step > (int64_t)(tps / 2) || step < -(int64_t)(tps / 2)) {
			sched.shift((int32_t)step);
			plan_now.until += (uint32_t)(int32_t)step;
			++st.clock_steps;
		}
	}
	have_last_time = true;
	last_ms = nowMs;
	last_ticks = t;
	return t;
}

template <typename TTransport>
uint32_t davis_sx1276<TTransport>::msFor(int32_t ticks) const {
	if (ticks <= 0) return 0;
	const uint32_t tps = sched.ticksPerSecond();
	return (uint32_t)(((uint64_t)ticks * 1000u + tps - 1u) / tps);
}

template <typename TTransport>
void davis_sx1276<TTransport>::applyPending(uint32_t now) {
	if (clock_changed) {
		clock_changed = false;
		sched.begin(param.band, active_wanted, now, ticksPerSecond());
		active_changes = 0;
	}
	if (band_pending) {
		band_pending = false;
		if (new_band != param.band) cal_pending = true;
		param.band = new_band;
		sched.begin(new_band, active_wanted, now, ticksPerSecond());
		active_changes = 0;
		in_rx = false;
	}
	if (active_changes) {
		for (uint8_t i = 0; i < kMaxStations; ++i)
			if (active_changes & (1u << i)) sched.setStationActive(i, (active_wanted >> i) & 1, now);
		active_changes = 0;
	}
	if (resync_pending) {
		resync_pending = false;
		sched.resync(now);
	}
}

// ---- packets out ----

template <typename TTransport>
void davis_sx1276<TTransport>::deliver(const DavisPacket& p) {
	if (ring_count >= kRing) {
		++st.dropped;
		return;
	}
	ring[(ring_head + ring_count) % kRing] = p;
	++ring_count;
}

template <typename TTransport>
bool davis_sx1276<TTransport>::readPacket(DavisPacket& out) {
	if (ring_count == 0) return false;
	out = ring[ring_head];
	ring_head = (uint8_t)((ring_head + 1) % kRing);
	--ring_count;
	return true;
}

template <typename TTransport>
void davis_sx1276<TTransport>::onFail() {
	// Configured, calibrated and tuned again from the start; the schedule
	// keeps its timing.
	in_rx = false;
	tuned_channel = 0xFF;
	have_signal = false;
}

// ---- register writes ----

template <typename TTransport>
void davis_sx1276<TTransport>::op3(uint8_t reg, uint8_t len, uint8_t v0, uint8_t v1, uint8_t v2) {
	if (op_count >= kMaxOps) return;
	Op& o = ops[op_count++];
	o.reg = reg; o.len = len;
	o.v[0] = v0; o.v[1] = v1; o.v[2] = v2;
}

template <typename TTransport>
void davis_sx1276<TTransport>::runOps(davis_sx1276_state_t after, uint32_t nowMs) {
	op_pos = 0;
	after_ops = after;
	this->enter(op_count ? dsx_write_ops : after, nowMs);
}

template <typename TTransport>
uint8_t davis_sx1276<TTransport>::rxConfig() const {
	return (uint8_t)(fsk::kRxAfcAuto | fsk::kRxAgcAuto | fsk::kRxTriggerPreamble);
}

// The Davis settings, then a calibration. Neighbouring registers go in
// one transfer (the address moves on after each byte, except the FIFO).
// Every value is whole: nothing is read and modified.
template <typename TTransport>
void davis_sx1276<TTransport>::queueConfiguration() {
	int16_t thresh = param.rssi_threshold_dbm;
	if (thresh > 0) thresh = 0;
	if (thresh < -127) thresh = -127;

	opsClear();
	// Sleep (from LoRa, the LongRangeMode bit is not taken until the chip
	// is asleep), sleep in FSK with LowFrequencyModeOn clear, standby.
	op(fsk::kRegOpMode, fsk::kOpSleep);
	op(fsk::kRegOpMode, fsk::kOpSleep);
	op(fsk::kRegOpMode, fsk::kOpStandby);
	op3(fsk::kRegBitrateMsb, 2, 0x06, 0x83, 0);			// 32 MHz / 0x0683 = 19.2 kb/s
	op3(fsk::kRegFdevMsb, 2, 0x00, 0xA1, 0);				// 161 x 61 Hz = 9.8 kHz deviation
	op(fsk::kRegPaRamp, fsk::kPaRampGaussian05);			// Gaussian BT 0.5, as the RFM69 setup
	op3(fsk::kRegLna, 3, fsk::kLnaG1Boost, rxConfig(), fsk::kRssiSmoothing8);
	op(fsk::kRegRssiThresh, (uint8_t)(-thresh * 2));
	op3(fsk::kRegRxBw, 2, param.wide_bandwidth ? fsk::kBw50kHz : fsk::kBw25kHz,
		param.wide_bandwidth ? fsk::kBw100kHz : fsk::kBw50kHz, 0);		// twice that during AFC
	op(fsk::kRegAfcFei, fsk::kAfcAutoClear);
	op(fsk::kRegPreambleDetect, fsk::kPreambleDetect2Bytes);	// Davis sends 4 bytes of 0xAA
	op(fsk::kRegOsc, fsk::kOscClkOutOff);
	op3(fsk::kRegSyncConfig, 3, (uint8_t)(fsk::kSyncAutoRestart | fsk::kSyncOn | fsk::kSyncSize2), 0xCB, 0x89);
	op3(fsk::kRegPacketConfig1, 3, fsk::kPacket1FixedNoCrc, fsk::kPacket2PacketMode, kPacketLen);	// CRC checked here (bits reversed)
	op(fsk::kRegDioMapping1, fsk::kDio0PayloadReadyDio2Sync);
	op(fsk::kRegIrqFlags2, fsk::kIrq2FifoOverrun);			// clears the FIFO
	queueCalibration();
}

// The band's middle: the channel nearest halfway between its lowest and
// highest (the tables are in hop order, not frequency order).
inline uint8_t davisMiddleChannel(davis_band_t band) {
	const uint8_t n = bandChannels(band);
	uint32_t lo = 0xFFFFFFFFu, hi = 0;
	for (uint8_t i = 0; i < n; ++i) {
		const uint8_t* f = bandFrf(band, i);
		const uint32_t v = ((uint32_t)f[0] << 16) | ((uint32_t)f[1] << 8) | f[2];
		if (v < lo) lo = v;
		if (v > hi) hi = v;
	}
	const uint32_t mid = lo + (hi - lo) / 2;
	uint8_t best = 0;
	uint32_t bestDiff = 0xFFFFFFFFu;
	for (uint8_t i = 0; i < n; ++i) {
		const uint8_t* f = bandFrf(band, i);
		const uint32_t v = ((uint32_t)f[0] << 16) | ((uint32_t)f[1] << 8) | f[2];
		const uint32_t d = v > mid ? v - mid : mid - v;
		if (d < bestDiff) { bestDiff = d; best = i; }
	}
	return best;
}

template <typename TTransport>
void davis_sx1276<TTransport>::queueCalibration() {
	const uint8_t* f = bandFrf(param.band, davisMiddleChannel(param.band));
	op(fsk::kRegOpMode, fsk::kOpStandby);
	op3(fsk::kRegFrfMsb, 3, f[0], f[1], f[2]);
	op(fsk::kRegImageCal, fsk::kImageCalStart);
}

template <typename TTransport>
void davis_sx1276<TTransport>::queueTune(uint8_t channel) {
	const uint8_t* f = bandFrf(param.band, channel);
	opsClear();
	op(fsk::kRegOpMode, fsk::kOpStandby);
	op3(fsk::kRegFrfMsb, 3, f[0], f[1], f[2]);				// taken when RX is entered from standby
	op(fsk::kRegIrqFlags2, fsk::kIrq2FifoOverrun);			// anything left from the last channel
	op(fsk::kRegOpMode, fsk::kOpRx);
}

// ---- a packet ----

template <typename TTransport>
void davis_sx1276<TTransport>::handlePacket(uint32_t nowMs) {
	DavisPacket p;
	for (uint8_t i = 0; i < kPacketLen; ++i) p.raw[i] = reverseBits(fifo[i]);	// sent LSB first
	p.feiHz = (int32_t)sig_afc * 15625 / 256;				// x 61.035 Hz
	p.rssi = sig_rssi;
	p.channel = tuned_channel;
	p.rxMs = rx_ms;
	p.rxTicks = rx_ticks;
	p.station = p.raw[0] & 0x07;
	p.viaRepeater = false;
	have_signal = false;

	bool retune = false;
	switch (checkCrc(p.raw)) {
	case davis_crc_bad:
		++st.crc_errors;
		break;
	case davis_crc_repeater:
		p.viaRepeater = true;
		if (param.accept_repeater && sched.station(p.station).active) {
			++st.packets;
			deliver(p);
		} else {
			++st.ignored;
		}
		break;
	case davis_crc_direct:
	default:
		if (sched.onPacket(p.station, p.channel, p.rxTicks)) {
			++st.packets;
			deliver(p);
			retune = true;
		} else {
			++st.ignored;
		}
		break;
	}

	if (retune) {
		this->enter(dsx_plan, nowMs);			// retune for what comes next
	} else {
		// Staying on this channel: restart the receiver for the next
		// packet (AutoRestartRxMode does too, once the FIFO is empty).
		opsClear();
		op(fsk::kRegRxConfig, (uint8_t)(rxConfig() | fsk::kRxRestartNoPllLock));
		runOps(dsx_listen, nowMs);
	}
}

// ---- the state machine ----

template <typename TTransport>
void davis_sx1276<TTransport>::main(uint32_t nowMs) {
	switch (this->_state) {
	case dsx_init:
		in_rx = false;
		tuned_channel = 0xFF;
		have_signal = false;
		cal_pending = false;
		this->enter(dsx_read_version, nowMs);
		break;

	case dsx_read_version:
		this->issued(this->readRegs(fsk::kRegVersion, reg_buf, 1), dsx_wait_version, nowMs);
		break;

	case dsx_wait_version:
		if (this->landed(nowMs)) {
			if (reg_buf[0] != fsk::kVersion) {
				this->fail(nowMs);					// no SX1276 there, or the bus is wired wrong
				break;
			}
			queueConfiguration();
			after_cal = dsx_verify_mode;
			cal_started = nowMs;
			runOps(dsx_cal_poll, nowMs);
		}
		break;

	case dsx_write_ops: {
		const Op& o = ops[op_pos];
		this->issued(this->writeRegs(o.reg, o.v, o.len), dsx_wait_write_ops, nowMs);
		break;
	}

	case dsx_wait_write_ops:
		if (this->landed(nowMs)) {
			if (++op_pos < op_count) this->enter(dsx_write_ops, nowMs);
			else this->enter(after_ops, nowMs);
		}
		break;

	case dsx_cal_poll:
		this->issued(this->readRegs(fsk::kRegImageCal, reg_buf, 1), dsx_wait_cal_poll, nowMs);
		break;

	case dsx_wait_cal_poll:
		if (this->landed(nowMs)) {
			if (reg_buf[0] & fsk::kImageCalRunning) {
				if (nowMs - cal_started > kImageCalTimeoutMs) {
					this->fail(nowMs);
					break;
				}
				this->enter(dsx_cal_poll, nowMs);
				this->sleep(1);						// it takes some ms
			} else {
				++st.image_cals;
				this->enter(after_cal, nowMs);
			}
		}
		break;

	case dsx_verify_mode:
		// FSK, HF, standby: the LoRa bit really cleared (the chip was
		// asleep when it was written) and the writes went in as writes.
		this->issued(this->readRegs(fsk::kRegOpMode, reg_buf, 1), dsx_wait_verify_mode, nowMs);
		break;

	case dsx_wait_verify_mode:
		if (this->landed(nowMs)) {
			if (reg_buf[0] != fsk::kOpStandby) {
				this->fail(nowMs);
				break;
			}
			this->enter(dsx_verify_sync, nowMs);
		}
		break;

	case dsx_verify_sync:
		this->issued(this->readRegs(fsk::kRegSyncValue1, reg_buf, 2), dsx_wait_verify_sync, nowMs);
		break;

	case dsx_wait_verify_sync:
		if (this->landed(nowMs)) {
			if (reg_buf[0] != 0xCB || reg_buf[1] != 0x89) {
				this->fail(nowMs);
				break;
			}
			if (!schedule_started) {
				clock_changed = false;
				sched.begin(param.band, active_wanted, clockNow(nowMs), ticksPerSecond());
				active_changes = 0;
				schedule_started = true;
			}
			this->enter(dsx_plan, nowMs);
		}
		break;

	case dsx_plan: {
		const uint32_t now = clockNow(nowMs);
		applyPending(now);
		if (cal_pending) {
			// A new band: calibrate there first, then plan again.
			cal_pending = false;
			in_rx = false;
			tuned_channel = 0xFF;
			opsClear();
			queueCalibration();
			after_cal = dsx_plan;
			cal_started = nowMs;
			runOps(dsx_cal_poll, nowMs);
			break;
		}
		plan_now = sched.plan(now);
		last_poll = nowMs;
		if (!in_rx || plan_now.channel != tuned_channel) {
			queueTune(plan_now.channel);
			tuned_channel = plan_now.channel;
			in_rx = true;
			have_signal = false;
			irq_pending = false;					// edges from the last channel
			pr_pending = false;
			++st.retunes;
			runOps(dsx_listen, nowMs);
		} else {
			this->enter(dsx_listen, nowMs);
		}
		break;
	}

	case dsx_listen: {
		if (band_pending || active_changes || resync_pending || clock_changed) {
			this->enter(dsx_plan, nowMs);
			break;
		}
		const uint32_t every = param.dio0_interrupt ? sx1276_detail::kBackstopMs : param.poll_ms;
		const uint32_t now = clockNow(nowMs);
		const int32_t toEnd = sched.expired(plan_now, now) ? 0 : (int32_t)(plan_now.until - now);
		const int32_t toPoll = (int32_t)(every - (nowMs - last_poll));
		if (irq_pending || toPoll <= 0 || toEnd <= 0) {
			// Issued here rather than in the next pass: the 4.2 ms between
			// the sync word and the end of the packet are the budget for
			// seeing SyncAddress and reading the signal. irq_pending is
			// cleared before the read, so an edge after the flags are
			// sampled is still seen next time round.
			irq_pending = false;
			this->issued(this->readRegs(fsk::kRegIrqFlags1, reg_buf, 2), dsx_wait_flags, nowMs);
		} else {
			const uint32_t endMs = msFor(toEnd);
			this->sleep(endMs < (uint32_t)toPoll ? endMs : (uint32_t)toPoll);
		}
		break;
	}

	case dsx_wait_flags:
		if (this->landed(nowMs)) {
			last_poll = nowMs;
			const uint32_t now = clockNow(nowMs);
			if (reg_buf[1] & fsk::kIrq2PayloadReady) {
				rx_ticks = pr_pending ? pr_ticks : now;
				pr_pending = false;
				// In ms: exact without a clock; with one, when it was seen.
				rx_ms = clock_ ? nowMs : rx_ticks / 16u;
				if (have_signal) {
					this->enter(dsx_read_fifo, nowMs);
				} else {
					signal_late = true;				// the sync word went by unseen
					this->enter(dsx_read_signal, nowMs);
				}
			} else if ((reg_buf[0] & fsk::kIrq1SyncAddress) && !have_signal) {
				signal_late = false;
				this->issued(this->readRegs(fsk::kRegRssiValue, sig_buf, sizeof sig_buf), dsx_wait_signal, nowMs);
			} else if (sched.expired(plan_now, now)) {
				this->enter(dsx_plan, nowMs);
			} else {
				this->enter(dsx_listen, nowMs);
			}
		}
		break;

	case dsx_read_signal:
		// RegRssiValue (0x11) through RegAfcLsb (0x1C) in one transfer.
		this->issued(this->readRegs(fsk::kRegRssiValue, sig_buf, sizeof sig_buf), dsx_wait_signal, nowMs);
		break;

	case dsx_wait_signal:
		if (this->landed(nowMs)) {
			sig_rssi = (int16_t)(-(int16_t)sig_buf[0] / 2);
			sig_afc = (int16_t)((sig_buf[fsk::kRegAfcMsb - fsk::kRegRssiValue] << 8)
				| sig_buf[fsk::kRegAfcMsb + 1 - fsk::kRegRssiValue]);
			have_signal = true;
			if (signal_late) {
				signal_late = false;
				++st.rssi_late;
				this->enter(dsx_read_fifo, nowMs);
			} else {
				this->enter(dsx_listen, nowMs);
			}
		}
		break;

	case dsx_read_fifo:
		// RegFifo again and again gives the next byte each time.
		this->issued(this->readRegs(fsk::kRegFifo, fifo, kPacketLen), dsx_wait_fifo, nowMs);
		break;

	case dsx_wait_fifo:
		if (this->landed(nowMs)) handlePacket(nowMs);
		break;

	case dsx_error:
		if (this->errorCleared(nowMs, kErrorBackoffMs)) this->enter(dsx_init, nowMs);
		break;

	default:
		this->enter(dsx_init, nowMs);
		break;
	}
}

} /* namespace DAVIS */
