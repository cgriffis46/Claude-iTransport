/*
 * spirit1.tpp: spirit1's member definitions (included by spirit1.h).
 */
#include "../inc/spirit1.h"

template <typename TTransport>
template <typename... TArgs>
spirit1<TTransport>::spirit1(const spirit1_param_t& param, TArgs&&... transportArgs)
	: Base(spirit1_init, spirit1_error, kBusTimeoutMs, std::forward<TArgs>(transportArgs)...), _param(param) {
	if (_param.preambleBytes < 1) _param.preambleBytes = 1;
	if (_param.preambleBytes > 32) _param.preambleBytes = 32;
	if (_param.syncBytes < 1) _param.syncBytes = 1;
	if (_param.syncBytes > 4) _param.syncBytes = 4;
	if (_param.payloadLen < 1) _param.payloadLen = 1;
	if (_param.payloadLen > spirit::kFifoSize) _param.payloadLen = spirit::kFifoSize;
	if (_param.pollMs < 1) _param.pollMs = 1;
	this->setDebugTag("spirit1");
}

template <typename TTransport>
void spirit1<TTransport>::onFail() {
	++_st.faults;
	_st.failState = (uint8_t)this->_state;
	const bool inOps = this->_state == spirit1_ops || this->_state == spirit1_wait_ops;
	_st.failOp = inOps ? _opPos : 0xFF;
	_st.failOpKind = inOps ? (uint8_t)_ops[_opPos].kind : 0xFF;
	_st.failAddr = inOps ? _ops[_opPos].addr : 0;
	_st.failMc = _mc[1];
	_st.failIrq0 = _irq[3];
	_loadReq = false;
	_fireReq = false;
	_unloadReq = false;
	_freqHz = 0;
	_txWaDone = false;
}

template <typename TTransport>
bool spirit1<TTransport>::load(uint32_t freqHz, const uint8_t* data, uint8_t len) {
	if (!ready() || data == nullptr || len != _param.payloadLen || !spirit::highBand(freqHz)) return false;
	memcpy(_tx, data, len);
	_loadHz = freqHz;
	_loadReq = true;
	wake();
	return true;
}

template <typename TTransport>
bool spirit1<TTransport>::fire() {
	if (!armed()) return false;
	_fireReq = true;
	wake();
	return true;
}

template <typename TTransport>
bool spirit1<TTransport>::takeSent(uint32_t* firedMs) {
	if (!_sent) return false;
	_sent = false;
	if (firedMs) *firedMs = _sentMs;
	return true;
}

// ---- transfers ----

template <typename TTransport>
typename spirit1<TTransport>::Op* spirit1<TTransport>::add(OpKind k) {
	if (_opCount >= sizeof(_ops) / sizeof(_ops[0])) {
		DBG_FAULT("spirit1", "op-overflow");
		_opOverflow = true;   // runOps() fails: never half a sequence
		return nullptr;
	}
	Op* o = &_ops[_opCount++];
	memset(o, 0, sizeof *o);
	o->kind = k;
	return o;
}

template <typename TTransport>
void spirit1<TTransport>::write(uint8_t addr, const uint8_t* v, uint8_t n) {
	Op* o = add(OpKind::Write);
	if (!o) return;
	o->addr = addr;
	if (n > sizeof o->v) n = sizeof o->v;
	memcpy(o->v, v, n);
	o->len = n;
}

template <typename TTransport>
void spirit1<TTransport>::read(uint8_t addr, uint8_t* dst, uint8_t n) {
	Op* o = add(OpKind::Read);
	if (!o) return;
	o->addr = addr;
	o->dst = dst;
	o->len = n;
}

template <typename TTransport>
void spirit1<TTransport>::cmd(uint8_t c) {
	Op* o = add(OpKind::Cmd);
	if (o) o->addr = c;
}

template <typename TTransport>
void spirit1<TTransport>::rmw(uint8_t addr, uint8_t clear, uint8_t set, const uint8_t* setFrom) {
	Op* o = add(OpKind::Rmw);
	if (!o) return;
	o->addr = addr;
	o->v[0] = clear;
	o->v[1] = set;
	o->setFrom = setFrom;
}

template <typename TTransport>
void spirit1<TTransport>::waitState(uint8_t st) {
	Op* o = add(OpKind::Wait);
	if (o) o->v[0] = st;
}

template <typename TTransport>
void spirit1<TTransport>::runOps(spirit1_state_t after, uint32_t nowMs) {
	_opPos = 0;
	_rmwPhase = 0;
	_lockWon = 0;
	_waitStartMs = nowMs;
	_afterOps = after;
	if (_opOverflow) {
		opsClear();
		this->fail(nowMs);
		return;
	}
	this->enter(_opCount ? spirit1_ops : after, nowMs);
}

template <typename TTransport>
bool spirit1<TTransport>::issueOp(const Op& o) {
	using namespace spirit;
	switch (o.kind) {
	case OpKind::Write: {
		const uint8_t h[2] = {kHdrWrite, o.addr};
		return this->beginWrite(h, 2, o.ptr ? o.ptr : o.v, o.len);
	}
	case OpKind::Read: {
		const uint8_t h[2] = {kHdrRead, o.addr};
		return this->beginRead(h, 2, o.dst, o.len);
	}
	case OpKind::Cmd: {
		const uint8_t h[2] = {kHdrCommand, o.addr};
		return this->beginWrite(h, 2, nullptr, 0);
	}
	case OpKind::Rmw:
		if (_rmwPhase == 0) {
			const uint8_t h[2] = {kHdrRead, o.addr};
			return this->beginRead(h, 2, &_rmwIn, 1);
		} else {
			const uint8_t h[2] = {kHdrWrite, o.addr};
			return this->beginWrite(h, 2, &_rmwOut, 1);
		}
	case OpKind::Wait: {
		const uint8_t h[2] = {kHdrRead, kMcState1};
		return this->beginRead(h, 2, _mc, 2);
	}
	}
	return false;
}

// SpiritRadioSetFrequencyBase() / SpiritManagementSetFrequencyBase() for
// the high band with no offset and channel 0 (Fc is the base): the VCO,
// then SYNT3..0.
template <typename TTransport>
void spirit1<TTransport>::queueSetFrequencyBase(uint32_t hz, bool refDiv) {
	using namespace spirit;
	rmw(kSynthConfig1, 0x06, vcoHigh(hz) ? 0x02 : 0x04);
	uint8_t s[4];
	synthRegs(synthWord(hz, _param.xtalHz, refDiv), searchWcp(hz), s);
	write(kSynt3, s, 4);
}

// SpiritRadioSetFrequencyBase() and SpiritManagementWaVcoCalibration(),
// the chip in READY (it always is here, so ST's STANDBY case never comes up).
template <typename TTransport>
void spirit1<TTransport>::queueFrequency(uint32_t hz) {
	using namespace spirit;
	const uint32_t x = _param.xtalHz;
	queueSetFrequencyBase(hz, _refDiv);
	uint32_t nFreq = synthHz(synthWord(hz, x, _refDiv), x, _refDiv);
	const bool restore = x > kDoubleXtalThr && !_refDiv;
	if (restore) {
		rmw(kSynthConfig1, 0x00, 0x80);
		queueSetFrequencyBase(nFreq, true);
		nFreq = synthHz(synthWord(nFreq, x, true), x, true);
	}
	write1(kVcoCurrent, 0x25);
	rmw(kProtocol2, 0x00, kProtocol2VcoCal);
	cmd(kCmdLockTx);
	waitState(kStateLock);
	read(kRcoVcoCalibrOut0, &_vcoTx, 1);
	cmd(kCmdReady);
	waitState(kStateReady);
	cmd(kCmdLockRx);
	waitState(kStateLock);
	read(kRcoVcoCalibrOut0, &_vcoRx, 1);
	cmd(kCmdReady);
	waitState(kStateReady);
	rmw(kProtocol2, kProtocol2VcoCal, 0x00);
	if (restore) {
		rmw(kSynthConfig1, 0x80, 0x00);
		queueSetFrequencyBase(nFreq, false);
	}
	rmw(kRcoVcoCalibrIn1, 0x7F, 0x00, &_vcoTx);
	rmw(kRcoVcoCalibrIn0, 0x7F, 0x00, &_vcoRx);
	++_st.vcoCals;
}

template <typename TTransport>
void spirit1<TTransport>::queueRadioInit() {
	using namespace spirit;
	const uint32_t x = _param.xtalHz;
	const bool digDiv = x >= kDoubleXtalThr;
	// SpiritRadioInit()
	write1(kSynthConfig0, 0xA0);
	cmd(kCmdStandby);
	waitState(kStateStandby);
	if (digDiv) rmw(kXoRcoTest, 0x08, 0x00);
	else rmw(kXoRcoTest, 0x00, 0x08);
	cmd(kCmdReady);
	waitState(kStateReady);
	rmw(kDemConfig, 0x02, 0x00);
	uint8_t drM, drE, fdM, fdE, bwM, bwE;
	datarateME(_param.bitRate, x, digDiv, &drM, &drE);
	fdevME(_param.fdevHz, x, &fdM, &fdE);
	chfltME(_param.chFltHz, x, digDiv, &bwM, &bwE);
	write1(kIfOffsetAna, ifOffsetAna(x));
	// XTAL_FLAG(fXO, halved above 30 MHz) >= 25 MHz: the 26 MHz flag
	const uint32_t flagHz = x > kDoubleXtalThr ? x / 2 : x;
	if (flagHz >= 25000000u) rmw(kAnaFuncConf0, 0x00, 0x40);
	else rmw(kAnaFuncConf0, 0x40, 0x00);
	write1(kChNum, 0);
	// channel space 100 kHz (ST's example; channel 0 is used), no offset
	const uint8_t ana[4] = {chSpaceFactor(100000, x), ifOffsetDig(x), 0, 0};
	write(kChSpace, ana, 4);
	// MOD1, MOD0, FDEV0 (keeping its bit 3), CHFLT: FDEV0 by RMW
	const uint8_t dig[2] = {drM, (uint8_t)((uint8_t)_param.mod | drE)};
	write(kMod1, dig, 2);
	rmw(kFdev0, 0xF7, (uint8_t)((fdE << 4) | fdM));
	write1(kChflt, (uint8_t)((bwM << 4) | bwE));
	rmw(kAfc2, 0x00, kAfc2FreezeOnSync);
	const uint8_t iqc[2] = {0x80, 0xE3};
	write(kIqc, iqc, 2);
	write1(kReg0xBC, 0x22);
}

template <typename TTransport>
void spirit1<TTransport>::queueConfig() {
	using namespace spirit;
	// SpiritRadioSetPALeveldBm(7, dBm), SpiritRadioSetPALevelMaxIndex(7)
	write1((uint8_t)(kPaPower8 + 7 - 7), paDbmToReg(actualHz(_param.baseHz), _param.powerDbm));
	rmw(kPaPower0, 0x07, 0x07);
	// SpiritPktBasicInit()
	rmw(kProtocol1, 0x20, kProtocol1AutoPcktFlt);
	rmw(kPcktFltOptions, kFltSource | kFltControl, 0x00);
	const uint8_t syncLen = (uint8_t)((_param.syncBytes - 1) << 1);
	const uint8_t ctrl[4] = {0x00, 0x00,
		(uint8_t)(((_param.preambleBytes - 1) << 3) | syncLen /* | fixed length 0 */), 0x00 /* no CRC, whitening, FEC */};
	write(kPcktCtrl4, ctrl, 4);
	rmw(kPcktFltOptions, kFltCrc, 0x00);
	uint8_t sync[4];
	for (int i = 0; i < 4; ++i) sync[i] = i < 3 - (syncLen >> 1) ? 0 : (uint8_t)(_param.syncWord >> (8 * i));
	write(kSync4, sync, 4);
	// SpiritPktBasicSetPayloadLength()
	_pcktLen[0] = 0;
	_pcktLen[1] = _param.payloadLen;
	write(kPcktLen1, _pcktLen, 2);
	// GPIO3: nIRQ; the IRQ mask: TX_DATA_SENT (and the TX FIFO error)
	write1(kGpio3Conf, kGpioDigOutLp);
	const uint8_t mask[4] = {0, 0, 0, (uint8_t)(kIrq0TxDataSent | kIrq0TxFifoError)};
	write(kIrqMask3, mask, 4);
	read(kIrqStatus3, _irq, 4);   // cleared
}

// ST's Spirit1StartTx() without the strobe: the frequency if it changed,
// the IRQ status cleared, the FIFO flushed and filled, and the first
// time SpiritManagementWaCmdStrobeTx()'s writes.
template <typename TTransport>
void spirit1<TTransport>::queueLoad() {
	using namespace spirit;
	if (_loadHz != _freqHz) {
		queueFrequency(_loadHz);
		_freqHz = _loadHz;
	}
	read(kIrqStatus3, _irq, 4);
	cmd(kCmdFlushTxFifo);
	Op* o = add(OpKind::Write);
	if (o) {
		o->addr = kLinearFifo;
		o->ptr = _tx;
		o->len = _param.payloadLen;
	}
	if (!_txWaDone) {
		rmw(kPaPower0, 0xC0, 0x00);   // LOAD_0_PF: the frequency is outside 150..470 MHz
		write1(kVcoBuffer, 0x11);
		write1(kPmConfig1, 0x20);
		_txWaDone = true;
	}
}

template <typename TTransport>
void spirit1<TTransport>::main(uint32_t nowMs) {
	using namespace spirit;
	switch (this->_state) {
	case spirit1_init:
		opsClear();
		_loadReq = _fireReq = _unloadReq = false;
		_freqHz = 0;
		_txWaDone = false;
		if (_param.pins) {
			_param.pins->shutdown(true);
			this->enter(spirit1_sdn_hold, nowMs);
		} else {
			cmd(kCmdSres);
			this->enter(spirit1_sdn_wait, nowMs);
		}
		break;

	case spirit1_sdn_hold:
		if (!this->elapsed(nowMs, kShutdownMs)) { this->sleepRemaining(nowMs, kShutdownMs); break; }
		_param.pins->shutdown(false);
		this->enter(spirit1_sdn_wait, nowMs);
		break;

	case spirit1_sdn_wait:
		// (the SRES queued in init, if any), READY, then who is there
		waitState(kStateReady);
		read(kDeviceInfo1, _info, 2);
		read(kSynthConfig1, _synthCfg1, 1);
		runOps(spirit1_check_id, nowMs);
		break;

	case spirit1_check_id:
		_st.partNumber = _info[0];
		_st.version = _info[1];
		if ((_info[0] == 0x00 && _info[1] == 0x00) || (_info[0] == 0xFF && _info[1] == 0xFF)) {
			DBG_FAULT("spirit1", "no-chip", _info[0], _info[1]);
			this->fail(nowMs);
			break;
		}
		DBG_EVENT("spirit1", "id", _info[0], _info[1]);
		_refDiv = (_synthCfg1[0] & 0x80) != 0;
		opsClear();
		DBG_EVENT("spirit1", "init");
		queueRadioInit();
		runOps(spirit1_base, nowMs);
		break;

	case spirit1_base:
		queueFrequency(_param.baseHz);
		_freqHz = _param.baseHz;
		runOps(spirit1_config, nowMs);
		break;

	case spirit1_config:
		queueConfig();
		runOps(spirit1_idle, nowMs);
		break;

	case spirit1_ops: {
		const Op& o = _ops[_opPos];
		this->issued(issueOp(o), spirit1_wait_ops, nowMs);
		break;
	}
	case spirit1_wait_ops:
		if (this->landed(nowMs)) {
			const Op& o = _ops[_opPos];
			if (o.kind == OpKind::Rmw && _rmwPhase == 0) {
				const uint8_t set = o.setFrom ? (uint8_t)(*o.setFrom & o.v[0]) : o.v[1];
				_rmwOut = (uint8_t)((_rmwIn & (uint8_t)~o.v[0]) | set);
				_rmwPhase = 1;
				this->enter(spirit1_ops, nowMs);
				break;
			}
			if (o.kind == OpKind::Wait) {
				const uint8_t st = (uint8_t)(_mc[1] >> 1);
				if (st != o.v[0]) {
					if (st == kStateLockWon && o.v[0] == kStateLock && ++_lockWon > kLockWonMax) {
						++_st.lockFails;
						DBG_FAULT("spirit1", "lockwon", (int32_t)_opPos);
						this->fail(nowMs);
					} else if (nowMs - _waitStartMs > kStateTimeoutMs) {
						DBG_FAULT("spirit1", "state", (int32_t)st, (int32_t)o.v[0]);
						this->fail(nowMs);
					} else {
						this->enter(spirit1_ops, nowMs);   // poll again
					}
					break;
				}
				_lockWon = 0;
			}
			_rmwPhase = 0;
			_waitStartMs = nowMs;
			if (++_opPos < _opCount) {
				this->enter(spirit1_ops, nowMs);
			} else {
				opsClear();
				if (_afterOps == spirit1_tx_wait) {   // the TX strobe has landed
					_firedMs = nowMs;
					_lastPollMs = nowMs;
					_irqPending = false;
				}
				_st.vcoTx = (uint8_t)(_vcoTx & 0x7F);
				_st.vcoRx = (uint8_t)(_vcoRx & 0x7F);
				this->enter(_afterOps, nowMs);
			}
		}
		break;

	case spirit1_idle:
		if (_loadReq) {
			_loadReq = false;
			opsClear();
			queueLoad();
			runOps(spirit1_armed, nowMs);
		} else {
			this->sleep(kIdleSleepMs);
		}
		break;

	case spirit1_armed:
		if (_unloadReq) {
			_unloadReq = false;
			this->enter(spirit1_idle, nowMs);
		} else if (_fireReq) {
			_fireReq = false;
			opsClear();
			_fifoErrSeen = false;
			cmd(kCmdTx);
			runOps(spirit1_tx_wait, nowMs);
		} else {
			this->sleep(kIdleSleepMs);
		}
		break;

	case spirit1_tx_wait: {
		// on air: preamble + sync + payload, at the bit rate
		const uint32_t bits = 8u * (_param.preambleBytes + _param.syncBytes + _param.payloadLen);
		const uint32_t airMs = (bits * 1000u + _param.bitRate - 1) / _param.bitRate;
		if (nowMs - _firedMs > airMs + kTxMarginMs) {
			DBG_FAULT("spirit1", "tx-timeout");
			this->fail(nowMs);
			break;
		}
		const bool irq = _irqPending;
		const bool due = (nowMs - _lastPollMs) >= _param.pollMs;
		if (irq || due) {
			_irqPending = false;
			_lastPollMs = nowMs;
			read(kIrqStatus3, _irq, 4);
			runOps(spirit1_tx_check, nowMs);
		} else {
			this->sleep(_param.pollMs - (nowMs - _lastPollMs));
		}
		break;
	}

	case spirit1_tx_check:
		// TX_DATA_SENT first: a SPIRIT1 on the B-L475E-IOT01A raised
		// TX_FIFO_ERROR as each packet ended (2026-12-06; the packets were
		// heard whole by a Davis console). ST's example doesn't enable it.
		if (_irq[3] & kIrq0TxDataSent) {
			if ((_irq[3] & kIrq0TxFifoError) || _fifoErrSeen) ++_st.txFifoErrors;
			_fifoErrSeen = false;
			++_st.sent;
			_sent = true;
			_sentMs = _firedMs;
			waitState(kStateReady);   // back in READY by itself (fails otherwise)
			runOps(spirit1_idle, nowMs);
		} else {
			// TX_FIFO_ERROR alone: the board's chip raised it before
			// TX_DATA_SENT twice in 260 packets (2026-12-06), already back in
			// READY, and nIRQ's edge had the status read in between. Keep
			// waiting for TX_DATA_SENT; a FIFO that really ran short never
			// sends it, and the air time's timeout fails the TX.
			if (_irq[3] & kIrq0TxFifoError) {
				if (!_fifoErrSeen) DBG_EVENT("spirit1", "tx-fifo-early");
				_fifoErrSeen = true;
			}
			// enter() resets the state's time: keep the TX's start in _firedMs
			this->enter(spirit1_tx_wait, nowMs);
		}
		break;

	case spirit1_error:
		if (this->errorCleared(nowMs, kErrorBackoffMs)) {
			DBG_EVENT("spirit1", "restart");
			this->enter(spirit1_init, nowMs);
		}
		break;
	}
}
