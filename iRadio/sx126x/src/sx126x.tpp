/*
 * sx126x.tpp
 *
 *  Member definitions of sx126x<TTransport>. Included at the end of
 *  inc/sx126x.h; not compiled on its own.
 */

#include "../inc/sx126x.h"

template <typename TTransport>
template <typename... TArgs>
sx126x<TTransport>::sx126x(const sx126x_param_t& p, TArgs&&... transportArgs)
	: Base(sx126x_init, sx126x_error, kBusTimeoutMs, std::forward<TArgs>(transportArgs)...),
	  _param(p), _cfg(lora::defaultConfig(915000000u)) {
	if (_param.pollMs == 0) _param.pollMs = 1;
	if (_param.maxPowerDbm > 22) _param.maxPowerDbm = 22;
	if (_param.currentLimitMa > 140) _param.currentLimitMa = 140;
	memset(_ops, 0, sizeof _ops);
	memset(_tx, 0, sizeof _tx);
	memset(_rxBuf, 0, sizeof _rxBuf);
	memset(_ver, 0, sizeof _ver);
	memset(_devErr, 0, sizeof _devErr);
	memset(_status, 0, sizeof _status);
	memset(_sync, 0, sizeof _sync);
	memset(_irq, 0, sizeof _irq);
	memset(_bufStatus, 0, sizeof _bufStatus);
	memset(_pktStatus, 0, sizeof _pktStatus);
	this->setDebugTag("sx126x");
}

// ---- requests ----

template <typename TTransport>
bool sx126x<TTransport>::transmit(const lora::Config& cfg, const uint8_t* data, uint8_t len) {
	if (!accepting() || !lora::valid(cfg) || len == 0 || data == nullptr) return false;
	_cfg = cfg;
	memcpy(_tx, data, len);
	_txLen = len;
	_req = Req::Tx;
	return true;
}

template <typename TTransport>
bool sx126x<TTransport>::receive(const lora::Config& cfg, uint16_t timeoutSymbols) {
	if (!accepting() || !lora::valid(cfg) || timeoutSymbols > 1023) return false;
	_cfg = cfg;
	_rxSymbols = timeoutSymbols > kMaxRxSymbols ? kMaxRxSymbols : timeoutSymbols;
	_req = Req::Rx;
	return true;
}

template <typename TTransport>
bool sx126x<TTransport>::standby() {
	if (!receivingContinuous()) return false;
	_req = Req::Standby;
	return true;
}

template <typename TTransport>
bool sx126x<TTransport>::powerDown() {
	if (!ready()) return false;
	if (!_asleep) _req = Req::Sleep;
	return true;
}

template <typename TTransport>
bool sx126x<TTransport>::takeEvent(lora::Event* e, uint8_t* buf, uint8_t cap) {
	if (_evCount == 0) return false;
	const Slot& s = _ev[_evHead];
	*e = s.e;
	if (buf && s.e.kind == lora::ev_rx_done) memcpy(buf, s.data, s.e.len < cap ? s.e.len : cap);
	_evHead = (uint8_t)((_evHead + 1) % kEvents);
	--_evCount;
	return true;
}

template <typename TTransport>
void sx126x<TTransport>::push(lora::EventKind k, uint32_t ticks, int16_t rssi, int8_t snr, uint8_t len) {
	if (_evCount == kEvents) {
		++_st.eventsDropped;
		DBG_FAULT("sx126x", "event-dropped", (int32_t)k);
		return;
	}
	Slot& s = _ev[(_evHead + _evCount) % kEvents];
	s.e.kind = k;
	s.e.ticks = ticks;
	s.e.rssiDbm = rssi;
	s.e.snrDb = snr;
	s.e.len = len;
	if (k == lora::ev_rx_done) memcpy(s.data, _rxBuf, len);
	++_evCount;
}

// ---- transfers ----

template <typename TTransport>
typename sx126x<TTransport>::Op* sx126x<TTransport>::add(OpKind k) {
	if (_opCount >= sizeof(_ops) / sizeof(_ops[0])) { DBG_FAULT("sx126x", "op-overflow"); return nullptr; }   // 16 at most (startup with a TCXO)
	Op* o = &_ops[_opCount++];
	memset(o, 0, sizeof *o);
	o->kind = k;
	return o;
}

template <typename TTransport>
void sx126x<TTransport>::cmd(uint8_t opcode, const uint8_t* params, uint8_t n) {
	Op* o = add(OpKind::Cmd);
	if (!o) return;
	o->hdr[0] = opcode;
	o->hdrLen = 1;
	if (n > sizeof o->v) n = sizeof o->v;
	if (n) memcpy(o->v, params, n);
	o->len = n;
}

template <typename TTransport>
void sx126x<TTransport>::writeReg(uint16_t addr, const uint8_t* v, uint8_t n) {
	Op* o = add(OpKind::Cmd);
	if (!o) return;
	o->hdr[0] = sx126::kCmdWriteRegister;
	o->hdr[1] = (uint8_t)(addr >> 8);
	o->hdr[2] = (uint8_t)addr;
	o->hdrLen = 3;
	if (n > sizeof o->v) n = sizeof o->v;
	memcpy(o->v, v, n);
	o->len = n;
}

template <typename TTransport>
void sx126x<TTransport>::readReg(uint16_t addr, uint8_t* dst, uint8_t n) {
	Op* o = add(OpKind::Read);
	if (!o) return;
	o->hdr[0] = sx126::kCmdReadRegister;
	o->hdr[1] = (uint8_t)(addr >> 8);
	o->hdr[2] = (uint8_t)addr;
	o->hdr[3] = sx126::kNop;   // the status byte
	o->hdrLen = 4;
	o->dst = dst;
	o->len = n;
}

template <typename TTransport>
void sx126x<TTransport>::readCmd(uint8_t opcode, uint8_t* dst, uint8_t n) {
	Op* o = add(OpKind::Read);
	if (!o) return;
	o->hdr[0] = opcode;
	o->hdr[1] = sx126::kNop;   // the status byte
	o->hdrLen = 2;
	o->dst = dst;
	o->len = n;
}

template <typename TTransport>
void sx126x<TTransport>::rmw(uint16_t addr, uint8_t clear, uint8_t set) {
	Op* o = add(OpKind::Rmw);
	if (!o) return;
	o->hdr[0] = (uint8_t)(addr >> 8);
	o->hdr[1] = (uint8_t)addr;
	o->v[0] = clear;
	o->v[1] = set;
}

template <typename TTransport>
void sx126x<TTransport>::runOps(sx126x_state_t after, uint32_t nowMs) {
	_opPos = 0;
	_rmwPhase = 0;
	_afterOps = after;
	this->enter(_opCount ? sx126x_ops : after, nowMs);
}

// BUSY low: the chip takes a command. A few re-checks at once (most
// commands keep it high for microseconds, and it rises only after
// chip-select does), then 1 ms sleeps (calibration, the TCXO starting,
// waking from sleep), and a fault after kBusyTimeoutMs.
template <typename TTransport>
bool sx126x<TTransport>::chipReady(uint32_t nowMs) {
	if (_param.pins == nullptr || !_param.pins->busy()) {
		_busySpins = 0;
		return true;
	}
	if (_busySpins == 0) _busySinceMs = nowMs;
	if (_busySpins < kBusySpins) {
		++_busySpins;
		return false;
	}
	if (nowMs - _busySinceMs > kBusyTimeoutMs) {
		DBG_FAULT("sx126x", "busy-stuck", (int32_t)this->_state);
		_busySpins = 0;
		this->fail(nowMs);
		return false;
	}
	if (_busySpins == kBusySpins) {
		++_busySpins;
		++_st.busyWaits;
	}
	this->sleep(1);
	return false;
}

template <typename TTransport>
bool sx126x<TTransport>::issueOp(const Op& o) {
	switch (o.kind) {
	case OpKind::Cmd:
		return this->beginWrite(o.hdr, o.hdrLen, o.ptr ? o.ptr : o.v, o.len);
	case OpKind::Read:
	case OpKind::Wake:
		return this->beginRead(o.hdr, o.hdrLen, o.dst, o.len);
	case OpKind::Rmw:
		if (_rmwPhase == 0) {
			const uint8_t h[4] = {sx126::kCmdReadRegister, o.hdr[0], o.hdr[1], sx126::kNop};
			return this->beginRead(h, 4, &_rmwIn, 1);
		} else {
			const uint8_t h[3] = {sx126::kCmdWriteRegister, o.hdr[0], o.hdr[1]};
			return this->beginWrite(h, 3, &_rmwOut, 1);
		}
	}
	return false;
}

// Startup, after the version string checked out. Every value is whole
// except the TX clamp (the datasheet's workaround 15.2 sets bits 4:1).
template <typename TTransport>
void sx126x<TTransport>::queueStartup() {
	using namespace sx126;
	cmd1(kCmdSetStandby, kStandbyRc);
	cmd2(kCmdClearDeviceErrors, 0, 0);   // so the read after calibrating is this startup's
	if (_param.tcxo != Tcxo::None) {
		const uint32_t steps = (uint32_t)_param.tcxoStartMs * kTimerStepsPerMs;
		const uint8_t p[4] = {(uint8_t)_param.tcxo, (uint8_t)(steps >> 16), (uint8_t)(steps >> 8), (uint8_t)steps};
		cmd(kCmdSetDio3AsTcxoCtrl, p, 4);
	}
	cmd1(kCmdSetRegulatorMode, _param.dcdc ? kRegulatorDcdc : kRegulatorLdo);
	cmd1(kCmdSetPacketType, kPacketTypeLoRa);
	cmd1(kCmdSetFallbackMode, kFallbackStdbyRc);
	// With a TCXO the power-on calibration ran without a clock: again,
	// now that DIO3 powers it (RadioLib calibrates in every startup).
	cmd1(kCmdCalibrate, kCalibrateAll);
	readCmd(kCmdGetDeviceErrors, _devErr, 2);
	if (_param.dio2RfSwitch) cmd1(kCmdSetDio2AsRfSwitch, 0x01);
	cmd2(kCmdSetBufferBaseAddr, 0x00, 0x00);   // TX and RX base both 0: one packet at a time
	const uint8_t irq[8] = {(uint8_t)(kIrqMask >> 8), (uint8_t)kIrqMask, (uint8_t)(kDio1Mask >> 8), (uint8_t)kDio1Mask, 0, 0, 0, 0};
	cmd(kCmdSetDioIrqParams, irq, 8);
	const uint8_t sync[2] = {syncWordMsb(_param.syncWord), syncWordLsb(_param.syncWord)};
	writeReg(kRegSyncWord, sync, 2);
	rmw(kRegTxClamp, 0, kTxClampBits);
	clearIrq(kIrqAll);
	{
		Op* o = add(OpKind::Read);   // GetStatus: the opcode, then the status byte
		if (o) { o->hdr[0] = kCmdGetStatus; o->hdrLen = 1; o->dst = _status; o->len = 1; }
	}
	readReg(kRegSyncWord, _sync, 2);
	_calBand[0] = _calBand[1] = 0;
}

// Everything that depends on the request's lora::Config.
template <typename TTransport>
void sx126x<TTransport>::queueModem(const lora::Config& c, bool forTx, uint8_t payloadLen) {
	using namespace sx126;
	cmd1(kCmdSetStandby, kStandbyRc);   // ends RX continuous; no change from standby
	uint8_t band[2];
	imageCalibration(c.freqHz, band);
	if (band[0] != _calBand[0] || band[1] != _calBand[1]) {
		cmd2(kCmdCalibrateImage, band[0], band[1]);
		_calBand[0] = band[0];
		_calBand[1] = band[1];
	}
	const uint32_t f = pllSteps(c.freqHz);
	const uint8_t fr[4] = {(uint8_t)(f >> 24), (uint8_t)(f >> 16), (uint8_t)(f >> 8), (uint8_t)f};
	cmd(kCmdSetRfFrequency, fr, 4);
	const uint8_t mod[4] = {c.sf, bandwidthCode(c.bw), c.cr, (uint8_t)(lora::lowDataRateOptimize(c.sf, c.bw) ? 1 : 0)};
	cmd(kCmdSetModulationParams, mod, 4);
	const uint8_t pkt[6] = {(uint8_t)(c.preamble >> 8), (uint8_t)c.preamble, kHeaderExplicit, payloadLen,
	                        (uint8_t)(c.crc ? 1 : 0), (uint8_t)(c.invertIq ? 1 : 0)};
	cmd(kCmdSetPacketParams, pkt, 6);
	if (forTx) {
		// Workaround 15.1: modulation quality at 500 kHz.
		const bool w = c.bw == lora::Bw::Bw500k;
		rmw(kRegTxModulation, w ? kTxModulationBit : 0, w ? 0 : kTxModulationBit);
	}
}

template <typename TTransport>
void sx126x<TTransport>::startRequest(uint32_t nowMs) {
	using namespace sx126;
	opsClear();
	_deadlineMs = 0;
	_rxBusy = false;
	switch (_req) {
	case Req::Tx: {
		_rxContinuous = false;
		queueModem(_cfg, true, _txLen);
		int8_t p = _cfg.powerDbm;
		if (p > _param.maxPowerDbm) p = _param.maxPowerDbm;
		if (p < -9) p = -9;
		const uint8_t pa[4] = {kPaDutyCycle, kPaHpMax, kPaDeviceSel1262, kPaLut};
		cmd(kCmdSetPaConfig, pa, 4);
		const uint8_t ocp = (uint8_t)((uint16_t)_param.currentLimitMa * 2u / 5u);   // after SetPaConfig, which resets it
		writeReg(kRegOcp, &ocp, 1);
		cmd2(kCmdSetTxParams, (uint8_t)p, kRamp200us);
		{
			Op* o = add(OpKind::Cmd);   // WriteBuffer at 0, straight from _tx
			if (o) { o->hdr[0] = kCmdWriteBuffer; o->hdr[1] = 0x00; o->hdrLen = 2; o->ptr = _tx; o->len = _txLen; }
		}
		clearIrq(kIrqAll);
		const uint8_t t[3] = {0, 0, 0};   // no timeout: the driver's deadline watches it
		cmd(kCmdSetTx, t, 3);
		rf(iPins::RfPath::Tx);
		_deadlineMs = lora::timeOnAirUs(_cfg, _txLen) / 1000u + kTxMarginMs;
		DBG_EVENT("sx126x", "tx", (int32_t)(_cfg.freqHz / 1000u), _cfg.sf, (int32_t)_cfg.bw, _txLen, p);
		_req = Req::None;
		_irqPending = false;
		_armStart = true;
		runOps(sx126x_tx_wait, nowMs);
		break;
	}
	case Req::Rx: {
		_rxContinuous = _rxSymbols == 0;
		queueModem(_cfg, false, kMaxPayload);
		const SymbTimeout t = symbTimeout(_rxSymbols);
		cmd1(kCmdSetLoRaSymbTimeout, _rxContinuous ? 0 : t.cmd);
		if (!_rxContinuous) writeReg(kRegSyncTimeout, &t.reg, 1);
		// Workaround 15.4: bit 2 cleared for inverted IQ, set otherwise.
		rmw(kRegIqPolarity, _cfg.invertIq ? kIqPolarityBit : 0, _cfg.invertIq ? 0 : kIqPolarityBit);
		const uint8_t gain = _param.rxBoosted ? kRxGainBoosted : kRxGainPowerSaving;
		writeReg(kRegRxGain, &gain, 1);
		clearIrq(kIrqAll);
		const uint32_t to = _rxContinuous ? kRxContinuous : kRxSingleTimer;
		const uint8_t r[3] = {(uint8_t)(to >> 16), (uint8_t)(to >> 8), (uint8_t)to};
		cmd(kCmdSetRx, r, 3);
		rf(iPins::RfPath::Rx);
		if (!_rxContinuous) {
			// A packet that begins inside the window is received whole.
			_deadlineMs = (uint32_t)(((uint64_t)lora::symbolUs(_cfg.sf, _cfg.bw) * _rxSymbols) / 1000u) +
			              lora::timeOnAirUs(_cfg, kMaxPayload) / 1000u + kRxMarginMs;
		}
		DBG_EVENT("sx126x", "rx", (int32_t)(_cfg.freqHz / 1000u), _cfg.sf, (int32_t)_cfg.bw, _rxSymbols, _cfg.invertIq ? 1 : 0);
		_req = Req::None;
		_irqPending = false;
		_armStart = true;
		runOps(sx126x_rx_wait, nowMs);
		break;
	}
	case Req::Standby:
		_rxContinuous = false;
		cmd1(kCmdSetStandby, kStandbyRc);
		clearIrq(kIrqAll);
		rf(iPins::RfPath::Off);
		DBG_EVENT("sx126x", "standby");
		_req = Req::None;
		runOps(sx126x_idle, nowMs);
		break;
	case Req::Sleep:
		cmd1(kCmdSetSleep, kSleepCold);
		rf(iPins::RfPath::Off);
		_asleep = true;   // BUSY stays high from here; the next request wakes it
		DBG_EVENT("sx126x", "sleep");
		_req = Req::None;
		runOps(sx126x_idle, nowMs);
		break;
	case Req::None:
		break;
	}
	_startMs = nowMs;
	_lastPollMs = nowMs;
}

// While transmitting or receiving: true when it is time to read the IRQ
// status (DIO1 rose, or a poll is due). Fails a TX or RX single that has
// gone on far too long.
template <typename TTransport>
bool sx126x<TTransport>::waitIrq(uint32_t nowMs, uint32_t deadlineMs) {
	if (deadlineMs && nowMs - _startMs > deadlineMs) {
		DBG_FAULT("sx126x", this->_state == sx126x_tx_wait ? "tx-stuck" : "rx-stuck", (int32_t)(nowMs - _startMs));
		this->fail(nowMs);
		return false;
	}
	if (_irqPending || nowMs - _lastPollMs >= _param.pollMs) {
		_lastPollMs = nowMs;
		return true;
	}
	this->sleep(_param.pollMs - (nowMs - _lastPollMs));
	return false;
}

// An RX single has ended (the chip is back in standby by itself).
template <typename TTransport>
void sx126x<TTransport>::endRx(uint32_t nowMs) {
	if (_rxContinuous) {
		runOps(sx126x_rx_wait, nowMs);
	} else {
		rf(sx126::iPins::RfPath::Off);
		runOps(sx126x_idle, nowMs);
	}
}

// ---- the state machine ----

template <typename TTransport>
void sx126x<TTransport>::main(uint32_t nowMs) {
	using namespace sx126;
	switch (this->_state) {
	case sx126x_init:
		_rxContinuous = false;
		_req = Req::None;
		_asleep = false;
		_rxBusy = false;
		_busySpins = 0;
		if (_param.pins == nullptr) {
			DBG_FAULT("sx126x", "no-pins");
			this->fail(nowMs);
			break;
		}
		if (_param.pins->canReset()) _param.pins->reset(true);
		this->enter(sx126x_reset_hold, nowMs);
		break;

	case sx126x_reset_hold:
		// Without NRESET this is just a pause before the first command.
		if (!this->elapsed(nowMs, kResetMs)) { this->sleepRemaining(nowMs, kResetMs); break; }
		if (_param.pins->canReset()) _param.pins->reset(false);
		this->enter(sx126x_reset_wait, nowMs);
		break;
	case sx126x_reset_wait:
		// The chip starts with BUSY high; give it a moment to raise it.
		if (!this->elapsed(nowMs, kResetMs)) { this->sleepRemaining(nowMs, kResetMs); break; }
		if (chipReady(nowMs)) this->enter(sx126x_read_version, nowMs);
		break;

	case sx126x_read_version:
		opsClear();
		readReg(kRegVersionString, _ver, sizeof _ver);
		runOps(sx126x_check_version, nowMs);
		break;
	case sx126x_check_version:
		if (memcmp(_ver, "SX126", 5) != 0) {
			DBG_FAULT("sx126x", "version", _ver[0], _ver[4], _ver[5]);
			this->fail(nowMs);
			break;
		}
		opsClear();
		queueStartup();
		runOps(sx126x_check_startup, nowMs);
		break;
	case sx126x_check_startup: {
		const uint16_t errors = (uint16_t)((_devErr[0] << 8) | _devErr[1]);
		if (errors != 0) {
			DBG_FAULT("sx126x", "dev-err", errors);   // 0x20: the TCXO / crystal didn't start
			this->fail(nowMs);
		} else if (chipMode(_status[0]) != kModeStbyRc) {
			DBG_FAULT("sx126x", "mode", _status[0]);
			this->fail(nowMs);
		} else if (_sync[0] != syncWordMsb(_param.syncWord) || _sync[1] != syncWordLsb(_param.syncWord)) {
			DBG_FAULT("sx126x", "sync", _sync[0], _sync[1]);
			this->fail(nowMs);
		} else {
			_asleep = false;
			DBG_EVENT("sx126x", "ready");
			this->enter(sx126x_idle, nowMs);
		}
		break;
	}

	case sx126x_ops: {
		const Op& o = _ops[_opPos];
		if (o.kind != OpKind::Wake && !chipReady(nowMs)) break;
		this->issued(issueOp(o), sx126x_wait_ops, nowMs);
		break;
	}
	case sx126x_wait_ops:
		if (this->landed(nowMs)) {
			const Op& o = _ops[_opPos];
			if (o.kind == OpKind::Rmw && _rmwPhase == 0) {
				_rmwOut = (uint8_t)((_rmwIn & (uint8_t)~o.v[0]) | o.v[1]);
				_rmwPhase = 1;
				this->enter(sx126x_ops, nowMs);
				break;
			}
			_rmwPhase = 0;
			if (++_opPos < _opCount) {
				this->enter(sx126x_ops, nowMs);
			} else {
				this->enter(_afterOps, nowMs);
				if (_armStart) {   // a TX or RX runs from here
					_armStart = false;
					_startMs = nowMs;
					_lastPollMs = nowMs;
				}
			}
		}
		break;

	case sx126x_idle:
		if (_req == Req::None) {
			this->sleep(kIdleSleepMs);
		} else if (_asleep) {
			// A transfer wakes it (BUSY is high while it sleeps); then the
			// startup again, since a cold sleep forgot everything.
			opsClear();
			Op* o = add(OpKind::Wake);
			if (o) { o->hdr[0] = kCmdGetStatus; o->hdrLen = 1; o->dst = _status; o->len = 1; }
			readReg(kRegVersionString, _ver, sizeof _ver);
			DBG_EVENT("sx126x", "wake");
			runOps(sx126x_check_version, nowMs);
		} else {
			startRequest(nowMs);
		}
		break;

	case sx126x_tx_wait:
	case sx126x_rx_wait:
		if (this->_state == sx126x_rx_wait && _req != Req::None) {   // a new request ends RX continuous
			startRequest(nowMs);
			break;
		}
		if (_rxBusy && nowMs - _rxBusySinceMs > lora::timeOnAirUs(_cfg, kMaxPayload) / 1000u + kRxMarginMs) {
			_rxBusy = false;   // a header that never became a packet
		}
		if (waitIrq(nowMs, _deadlineMs)) {
			_waitState = this->_state;
			opsClear();
			readCmd(kCmdGetIrqStatus, _irq, 2);
			runOps(sx126x_check_irq, nowMs);
		}
		break;

	case sx126x_check_irq: {
		const uint16_t flags = (uint16_t)((_irq[0] << 8) | _irq[1]);
		const uint32_t when = _irqPending ? _irqTicks : nowTicks(nowMs);
		_irqPending = false;
		if (flags == 0) {
			this->enter(_waitState, nowMs);
			break;
		}
		opsClear();
		clearIrq(flags);   // just these: one that came since stays for the next read
		if (_waitState == sx126x_tx_wait) {
			if (flags & kIrqTxDone) {
				++_st.txDone;
				push(lora::ev_tx_done, when, 0, 0, 0);
				DBG_EVENT("sx126x", "tx-done", (int32_t)(nowMs - _startMs));
				rf(iPins::RfPath::Off);
				runOps(sx126x_idle, nowMs);   // the chip is back in standby by itself
			} else {
				runOps(sx126x_tx_wait, nowMs);
			}
			break;
		}
		if (flags & kIrqRxDone) {
			_rxBusy = false;
			if (flags & kIrqCrcError) {
				++_st.crcErrors;
				push(lora::ev_crc_error, when, 0, 0, 0);
				DBG_FAULT("sx126x", "crc");
				endRx(nowMs);
			} else {
				_rxTicks = when;
				readCmd(kCmdGetRxBufferStatus, _bufStatus, 2);
				readCmd(kCmdGetPacketStatus, _pktStatus, 3);
				runOps(sx126x_fetch_packet, nowMs);
			}
		} else if ((flags & kIrqTimeout) && !_rxContinuous) {
			++_st.rxTimeouts;
			push(lora::ev_rx_timeout, when, 0, 0, 0);
			DBG_EVENT("sx126x", "rx-timeout");
			endRx(nowMs);
		} else if (flags & kIrqHeaderError) {
			// A packet whose header failed its CRC: in an RX single, as a CRC
			// error (a packet came, nothing to deliver); listening, carry on.
			_rxBusy = false;
			++_st.headerErrors;
			DBG_FAULT("sx126x", "header");
			if (!_rxContinuous) {
				++_st.crcErrors;
				push(lora::ev_crc_error, when, 0, 0, 0);
			}
			endRx(nowMs);
		} else {
			if (flags & kIrqHeaderValid) {   // a packet is arriving
				if (!_rxBusy) _rxBusySinceMs = nowMs;
				_rxBusy = true;
			}
			runOps(sx126x_rx_wait, nowMs);
		}
		break;
	}

	case sx126x_fetch_packet:
		_rxLen = _bufStatus[0];
		if (_rxLen == 0) {   // an empty packet: nothing to read
			this->enter(sx126x_deliver, nowMs);
			break;
		}
		opsClear();
		{
			Op* o = add(OpKind::Read);   // ReadBuffer from where this packet starts
			if (o) { o->hdr[0] = kCmdReadBuffer; o->hdr[1] = _bufStatus[1]; o->hdr[2] = kNop; o->hdrLen = 3; o->dst = _rxBuf; o->len = _rxLen; }
		}
		runOps(sx126x_deliver, nowMs);
		break;
	case sx126x_deliver: {
		const int16_t rssi = packetRssiDbm(_pktStatus[0]);
		const int8_t snr = packetSnrDb(_pktStatus[1]);
		++_st.rxDone;
		push(lora::ev_rx_done, _rxTicks, rssi, snr, _rxLen);
		DBG_EVENT("sx126x", "rx-done", _rxLen, rssi, snr);
		opsClear();
		endRx(nowMs);
		break;
	}

	case sx126x_error:
		if (this->errorCleared(nowMs, kErrorBackoffMs)) this->enter(sx126x_init, nowMs);
		break;

	default:
		this->enter(sx126x_init, nowMs);
		break;
	}
}

template <typename TTransport>
void sx126x<TTransport>::onFail() {
	++_st.faults;
	_req = Req::None;
	_rxContinuous = false;
	_rxBusy = false;
	_irqPending = false;
	_armStart = false;
	rf(sx126::iPins::RfPath::Off);
	push(lora::ev_fault, 0, 0, 0, 0);
}
