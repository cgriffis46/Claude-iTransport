/*
 * vs1053.cpp
 *
 *  See vs1053.h. Section numbers are those of VLSI's VS1053b datasheet
 *  v1.20.
 */

#include "vs1053.h"
#include <string.h>

using namespace vs10xx;

// ---- the two chip selects -------------------------------------------------

bool Bus::sciWrite(uint8_t reg, uint16_t value) {
	_hdr[0] = kSciWrite;
	_hdr[1] = reg;
	_tx[0] = (uint8_t)(value >> 8);
	_tx[1] = (uint8_t)value;
	_last = &_sci;
	return _sci.beginWrite(_hdr, 2, _tx, 2);
}

bool Bus::sciRead(uint8_t reg) {
	_hdr[0] = kSciRead;
	_hdr[1] = reg;
	_last = &_sci;
	return _sci.beginRead(_hdr, 2, _rx, 2);
}

bool Bus::sdiWrite(const uint8_t* data, size_t len) {
	_last = &_sdi;
	return _sdi.beginWrite(nullptr, 0, data, len);
}

// ---- SCI_HDAT0/1 (9.6.9) --------------------------------------------------

void vs10xx::decodeHeader(uint16_t hdat0, uint16_t hdat1, Format* format, uint16_t* kbps, uint32_t* mpegRate) {
	*kbps = 0;
	*mpegRate = 0;
	if (hdat1 >= 0xFFE0) {
		const uint8_t id = (hdat1 >> 3) & 3;
		const uint8_t layer = (hdat1 >> 1) & 3;   // 3 I, 2 II, 1 III
		*format = layer == 1 ? Format::Mp3 : layer == 2 ? Format::Mp2 : layer == 3 ? Format::Mp1 : Format::Unknown;
		if (layer == 0) return;
		// The bitrate table (9.6.9): [layer I, II, III][ID 3, ID 0..2][index 1..14]
		static const uint16_t kRate[3][2][14] = {
			{{32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448},
			 {32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256}},
			{{32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384},
			 {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}},
			{{32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
			 {8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160}},
		};
		const uint8_t li = (uint8_t)(3 - layer);         // 0 I, 1 II, 2 III
		const uint8_t bi = (uint8_t)(hdat0 >> 12);
		if (bi >= 1 && bi <= 14) *kbps = kRate[li][id == 3 ? 0 : 1][bi - 1];
		static const uint32_t kFs[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
		const uint8_t ri = (hdat0 >> 10) & 3;
		if (ri < 3) *mpegRate = kFs[id == 3 ? 0 : id == 2 ? 1 : 2][ri];
		return;
	}
	switch (hdat1) {
	case 0:          *format = Format::None; return;
	case HDAT1_WAV:  *format = Format::Wav; break;
	case HDAT1_ADTS: *format = Format::AacAdts; break;
	case HDAT1_ADIF: *format = Format::AacAdif; break;
	case HDAT1_M4A:  *format = Format::AacM4a; break;
	case HDAT1_WMA:  *format = Format::Wma; break;
	case HDAT1_MIDI: *format = Format::Midi; break;
	case HDAT1_OGG:  *format = Format::Ogg; break;
	default:         *format = Format::Unknown; return;
	}
	*kbps = (uint16_t)((uint32_t)hdat0 * 8u / 1000u);   // HDAT0: bytes a second
}

// ---- the driver -------------------------------------------------------------

vs1053::vs1053(const vs1053_param_t& param, iBlockTransport& sci, iBlockTransport& sdi)
	: Base(vs1053_init, vs1053_error, kBusTimeoutMs, sci, sdi),
	  _p(param), _volL(param.volLeft), _volR(param.volRight), _bass(param.bass) {
	memset(&_info, 0, sizeof(_info));
	memset(&_stats, 0, sizeof(_stats));
	memset(_chunk, 0, sizeof(_chunk));
	setDebugTag("vs1053");
}

uint16_t vs1053::baseMode() const {
	// Two chip selects: never SM_SDISHARE. Never the bits that act.
	return (uint16_t)((_p.modeBits & ~(SM_RESET | SM_CANCEL | SM_TESTS | SM_SDISHARE | SM_ADPCM)) | SM_SDINEW);
}

bool vs1053::request(Req r) {
	Req expected = Req::None;
	if (!_req.compare_exchange_strong(expected, r)) return false;
	wake();
	return true;
}

bool vs1053::play(audio::iAudioSource* src) {
	if (src == nullptr || !ready()) return false;
	_reqSrc = src;
	return request(Req::Play);
}

bool vs1053::stop() {
	if (_phase.load() != Phase::Playing) return false;
	return request(Req::Stop);
}

bool vs1053::sineTest(uint8_t n) {
	if (!ready()) return false;
	_sineN = n;
	return request(Req::Sine);
}

bool vs1053::endTest() {
	if (_phase.load() != Phase::Sine) return false;
	return request(Req::EndTest);
}

bool vs1053::setVolume(uint8_t left, uint8_t right) {
	if (left > kVolSilent || right > kVolSilent) return false;   // 0xFF is the analog power-down
	_volL = left;
	_volR = right;
	_volPending.store(true);
	wake();
	return true;
}

bool vs1053::setBass(uint16_t bass) {
	_bass = bass;
	_bassPending.store(true);
	wake();
	return true;
}

bool vs1053::takeResult(Result* r) {
	const Result got = _result.exchange(Result::None);
	if (got == Result::None) return false;
	*r = got;
	return true;
}

// ---- the operation queue ----------------------------------------------------

void vs1053::queueWrite(uint8_t reg, uint16_t value) {
	if (_opCount >= kMaxOps) return;   // can't happen: every list here is shorter
	// The registers that hold DREQ low longer than 100 CLKI (9.6's table).
	const bool slow = (reg == SCI_MODE && (value & SM_RESET)) || reg == SCI_CLOCKF ||
	                  reg == SCI_AUDATA || reg == SCI_AIADDR;
	_ops[_opCount++] = Op{OpKind::Write, reg, value, nullptr, slow};
}

void vs1053::queueRead(uint8_t reg, uint16_t* out) {
	if (_opCount >= kMaxOps) return;
	_ops[_opCount++] = Op{OpKind::Read, reg, 0, out, false};
}

void vs1053::queuePending() {
	if (_volPending.exchange(false)) queueWrite(SCI_VOL, volWord());
	if (_bassPending.exchange(false)) queueWrite(SCI_BASS, _bass);
}

void vs1053::runOps(After after, uint32_t nowMs) {
	_after = after;
	_opIndex = 0;
	enter(vs1053_ops, nowMs);
}

bool vs1053::dreqHigh(bool spin) const {
	const uint8_t n = spin ? kDreqSpins : 1;
	for (uint8_t i = 0; i < n; ++i) {
		if (_p.pins->dreq()) return true;
	}
	return false;
}

// True with DREQ high. Low: sleeps, and fails once it has been low for
// param.dreqTimeoutMs. When it rises again the state's timer starts over,
// so the bus timeout of the transfer that follows isn't eaten by the wait.
bool vs1053::waitDreq(uint32_t nowMs) {
	if (dreqHigh(true)) {
		if (_dreqLow) {
			_dreqLow = false;
			enter(_state, nowMs);
		}
		return true;
	}
	if (!_dreqLow) {
		_dreqLow = true;
		_dreqLowSince = nowMs;
	} else if (nowMs - _dreqLowSince >= _p.dreqTimeoutMs) {
		fault(Fault::DreqStuck, nowMs);
		return false;
	}
	sleep(_p.pollMs);
	return false;
}

void vs1053::fault(Fault f, uint32_t nowMs) {
	_faultCause = f;
	fail(nowMs);
}

void vs1053::onFail() {
	_up.store(false);
	_fault = _faultCause == Fault::None ? Fault::Bus : _faultCause;
	_faultCause = Fault::None;
	++_stats.faults;
	const Phase ph = _phase.load();
	if (ph != Phase::Idle && ph != Phase::Sine && ph != Phase::SineEnd) _result.store(Result::Fault);
	_phase.store(Phase::Idle);
	_src = nullptr;
	_opCount = 0;
	_outLen = 0;
	_needModeCheck = false;
	_sinePending = false;
	_dreqLow = false;
	memset(&_info, 0, sizeof(_info));
	_info.paramVersion = _pver;
}

void vs1053::finish(Result r, uint32_t nowMs) {
	switch (r) {
	case Result::Ended: ++_stats.ended; break;
	case Result::Stopped: ++_stats.stopped; break;
	case Result::SourceFailed: ++_stats.sourceFailed; break;
	default: break;
	}
	_phase.store(Phase::Idle);
	_src = nullptr;
	_outLen = 0;
	_needModeCheck = false;
	memset(&_info, 0, sizeof(_info));
	_info.paramVersion = _pver;
	_result.store(r);
	enter(vs1053_idle, nowMs);
}

// SM_CANCEL never cleared (10.5.1 step 6, 10.5.2 step 3): a software reset,
// then the settings again (MODE's own bits, and CLOCKF, are written again
// since 10.3 doesn't say which survive; VOL does, 9.6.11).
void vs1053::softReset(Result r, uint32_t nowMs) {
	_pendingResult = r;
	_phase.store(Phase::Recover);
	++_stats.softResets;
	_opCount = 0;
	_outLen = 0;
	_needModeCheck = false;
	queueWrite(SCI_MODE, (uint16_t)(baseMode() | SM_RESET));
	queueWrite(SCI_MODE, baseMode());
	queueWrite(SCI_CLOCKF, _p.clockf);
	_volPending.store(false);
	_bassPending.store(false);
	queueWrite(SCI_VOL, volWord());
	queueWrite(SCI_BASS, _bass);
	runOps(After::Recovered, nowMs);
}

void vs1053::updateInfo() {
	uint16_t kbps = 0;
	uint32_t mpegRate = 0;
	Format f = Format::None;
	decodeHeader(_hdat0, _hdat1, &f, &kbps, &mpegRate);
	_info.format = f;
	_info.hdat0 = _hdat0;
	_info.hdat1 = _hdat1;
	_info.audata = _audata;
	_info.decodeTimeS = _dtime;
	_info.kbps = kbps;
	// SCI_AUDATA (9.6.6): 15:1 half the sample rate, 0 stereo.
	_info.sampleRate = _audata == 0 ? mpegRate : (uint32_t)(_audata & 0xFFFE);
	_info.channels = _audata == 0 ? 0 : ((_audata & 1) ? 2 : 1);
}

// Fills _chunk for the phase, or queues what comes first. Leaves
// _outLen 0 if there is nothing to send now.
void vs1053::prepareChunk(uint32_t nowMs) {
	const uint8_t fill = (uint8_t)_fill;
	switch (_phase.load()) {
	case Phase::Playing: {
		const size_t n = _src->read(_chunk, kSdiChunk);
		if (n > 0) {
			_starving = false;
			_outLen = (uint8_t)n;
			_outKind = Out::File;
			return;
		}
		if (_src->failed() || _src->ended()) {
			// The whole file is in: endFillByte, 2052 of it, then SM_CANCEL (10.5.1).
			_pendingResult = _src->failed() ? Result::SourceFailed : Result::Ended;
			_phase.store(Phase::EndFill);
			_fillLeft = kEndFillBytes;
			_opCount = 0;
			queueWrite(SCI_WRAMADDR, kParamEndFillByte);
			queueRead(SCI_WRAM, &_fill);
			runOps(After::FillRead, nowMs);
			return;
		}
		if (!_starving) {
			_starving = true;
			++_stats.starved;
		}
		sleep(_p.pollMs);
		return;
	}
	case Phase::EndFill:
	case Phase::Tail:
		if (_fillLeft == 0) {
			if (_phase.load() == Phase::Tail) {
				finish(_pendingResult, nowMs);
				return;
			}
			_phase.store(Phase::EndCancel);
			_cancelBytes = 0;
			_cancelStart = nowMs;
			_opCount = 0;
			queueWrite(SCI_MODE, (uint16_t)(baseMode() | SM_CANCEL));
			runOps(After::Run, nowMs);
			return;
		}
		_outLen = (uint8_t)(_fillLeft < kSdiChunk ? _fillLeft : kSdiChunk);
		memset(_chunk, fill, _outLen);
		_outKind = Out::Fill;
		return;
	case Phase::EndCancel:
		memset(_chunk, fill, kSdiChunk);
		_outLen = kSdiChunk;
		_outKind = Out::Fill;
		return;
	case Phase::Cancel: {
		// The file goes on while SM_CANCEL is set (10.5.2); fill bytes when
		// the source has none ready (or none left).
		const size_t n = _src != nullptr ? _src->read(_chunk, kSdiChunk) : 0;
		if (n > 0) {
			_outLen = (uint8_t)n;
			_outKind = Out::File;
		} else {
			memset(_chunk, fill, kSdiChunk);
			_outLen = kSdiChunk;
			_outKind = Out::Fill;
		}
		return;
	}
	default:   // Idle, Recover, Sine, SineEnd: nothing of the file
		return;
	}
}

void vs1053::chunkLanded(uint32_t nowMs) {
	const uint8_t n = _outLen;
	_outLen = 0;
	++_stats.chunks;
	if (_outKind == Out::File) _stats.bytes += n;
	else if (_outKind == Out::Fill) _stats.fillBytes += n;

	switch (_phase.load()) {
	case Phase::EndFill:
	case Phase::Tail:
		_fillLeft = (uint16_t)(_fillLeft > n ? _fillLeft - n : 0);
		break;
	case Phase::EndCancel:
	case Phase::Cancel:
		_cancelBytes = (uint16_t)(_cancelBytes + n);
		_needModeCheck = true;    // SM_CANCEL read after every 32 bytes
		break;
	case Phase::SineEnd:
		// The exit sequence is in: SM_TESTS off again.
		_opCount = 0;
		queueWrite(SCI_MODE, baseMode());
		runOps(After::Idle, nowMs);
		return;
	default:
		break;
	}
	enter(vs1053_run, nowMs);
}

void vs1053::afterOps(uint32_t nowMs) {
	_opCount = 0;
	switch (_after) {
	case After::Startup: {
		if (_status == 0x0000 || _status == 0xFFFF) { fault(Fault::NoChip, nowMs); return; }
		if (((_status & SS_VER_MASK) >> SS_VER_SHIFT) != kVersionVs1053) { fault(Fault::WrongChip, nowMs); return; }
		if (!(_mode & SM_SDINEW)) { fault(Fault::ModeWrong, nowMs); return; }
		// The basic registers (10.2), then read back what can be.
		_volPending.store(false);
		_bassPending.store(false);
		_cfgVol = volWord();
		queueWrite(SCI_MODE, baseMode());
		queueWrite(SCI_CLOCKF, _p.clockf);
		queueWrite(SCI_VOL, _cfgVol);
		queueWrite(SCI_BASS, _bass);
		queueRead(SCI_CLOCKF, &_rbClock);
		queueRead(SCI_VOL, &_rbVol);
		queueWrite(SCI_WRAMADDR, kParamVersion);
		queueRead(SCI_WRAM, &_pver);
		runOps(After::Config, nowMs);
		return;
	}
	case After::Config:
		if (_rbClock != _p.clockf || _rbVol != _cfgVol) { fault(Fault::ConfigMismatch, nowMs); return; }
		_info.paramVersion = _pver;
		++_stats.starts;
		_fault = Fault::None;
		_up.store(true);
		if (_sinePending) {
			_sinePending = false;
			queueWrite(SCI_MODE, (uint16_t)(baseMode() | SM_TESTS));
			runOps(After::SineStart, nowMs);
			return;
		}
		enter(vs1053_idle, nowMs);
		return;
	case After::Idle:
		_phase.store(Phase::Idle);
		enter(vs1053_idle, nowMs);
		return;
	case After::Run:
	case After::FillRead:
		enter(vs1053_run, nowMs);
		return;
	case After::Info:
		updateInfo();
		_infoDue = nowMs + _p.infoPeriodMs;
		enter(vs1053_run, nowMs);
		return;
	case After::CancelCheck: {
		const bool cleared = !(_mode & SM_CANCEL);
		if (_phase.load() == Phase::EndCancel) {
			if (cleared) { finish(_pendingResult, nowMs); return; }
			if (_cancelBytes >= kCancelMaxBytes) { softReset(_pendingResult, nowMs); return; }
		} else {   // Cancel
			if (cleared) {
				// 10.5.2 step 4: endFillByte now, 2052 of it, done.
				_phase.store(Phase::Tail);
				_fillLeft = kEndFillBytes;
				queueWrite(SCI_WRAMADDR, kParamEndFillByte);
				queueRead(SCI_WRAM, &_fill);
				runOps(After::FillRead, nowMs);
				return;
			}
			if (_cancelBytes >= kCancelMaxBytes || nowMs - _cancelStart >= kCancelMaxMs) {
				softReset(Result::Stopped, nowMs);
				return;
			}
		}
		enter(vs1053_run, nowMs);
		return;
	}
	case After::Recovered:
		finish(_pendingResult, nowMs);
		return;
	case After::SineStart:
		// 10.12.1: 0x53 0xEF 0x6E n, then four zeros.
		memcpy(_chunk, kSineStart, 4);
		_chunk[3] = _sineN;
		memset(_chunk + 4, 0, 4);
		_outLen = 8;
		_outKind = Out::Test;
		_phase.store(Phase::Sine);
		enter(vs1053_run, nowMs);
		return;
	}
}

void vs1053::main(uint32_t nowMs) {
	switch (_state) {
	case vs1053_init:
		_up.store(false);
		_opCount = 0;
		_outLen = 0;
		_dreqLow = false;
		_phase.store(Phase::Idle);
		_hwReset = _p.pins->canReset();
		if (_hwReset) {
			_p.pins->reset(true);
			enter(vs1053_reset_hold, nowMs);
		} else {
			enter(vs1053_boot_wait, nowMs);
		}
		break;

	case vs1053_reset_hold:
		if (elapsed(nowMs, kResetHoldMs)) {
			_p.pins->reset(false);
			enter(vs1053_boot_wait, nowMs);
		} else {
			sleepRemaining(nowMs, kResetHoldMs);
		}
		break;

	case vs1053_boot_wait:
		// Nothing is sent before DREQ rises (4.6). After XRESET it does so
		// within 50000 XTALI cycles; after power-up too.
		if (_hwReset && !elapsed(nowMs, kSlowOpMs)) {   // DREQ may not have fallen yet
			sleepRemaining(nowMs, kSlowOpMs);
			break;
		}
		if (dreqHigh(false)) {
			_opCount = 0;
			if (!_hwReset) queueWrite(SCI_MODE, (uint16_t)(SM_SDINEW | SM_RESET));
			queueRead(SCI_STATUS, &_status);
			queueRead(SCI_MODE, &_mode);
			runOps(After::Startup, nowMs);
		} else if (elapsed(nowMs, kBootMs)) {
			fault(Fault::NoBoot, nowMs);
		} else {
			sleep(1);
		}
		break;

	case vs1053_ops: {
		if (_opIndex >= _opCount) {
			afterOps(nowMs);
			break;
		}
		if (!waitDreq(nowMs)) break;
		const Op& op = _ops[_opIndex];
		issued(op.kind == OpKind::Write ? this->sciWrite(op.reg, op.value) : this->sciRead(op.reg),
		       vs1053_ops_wait, nowMs);
		break;
	}

	case vs1053_ops_wait:
		if (landed(nowMs)) {
			const Op& op = _ops[_opIndex];
			if (op.kind == OpKind::Read && op.out != nullptr) *op.out = this->sciValue();
			++_stats.sciOps;
			enter(vs1053_ops_dreq, nowMs);
		}
		break;

	case vs1053_ops_dreq: {
		const Op& op = _ops[_opIndex];
		if (op.slow && !elapsed(nowMs, kSlowOpMs)) {
			sleepRemaining(nowMs, kSlowOpMs);
			break;
		}
		if (dreqHigh(true)) {
			++_opIndex;
			enter(vs1053_ops, nowMs);
		} else if (elapsed(nowMs, (op.reg == SCI_MODE && (op.value & SM_RESET)) ? kBootMs : kSciDreqMs)) {
			fault(op.reg == SCI_MODE && (op.value & SM_RESET) ? Fault::NoBoot : Fault::DreqStuck, nowMs);
		} else {
			sleep(1);
		}
		break;
	}

	case vs1053_idle: {
		const Req r = _req.load();
		if (r == Req::Play) {
			_src = _reqSrc;
			_req.store(Req::None);
			_phase.store(Phase::Playing);
			++_stats.plays;
			_starving = false;
			_fill = 0;
			memset(&_info, 0, sizeof(_info));
			_info.paramVersion = _pver;
			_infoDue = nowMs + _p.infoPeriodMs;
			// DECODE_TIME isn't cleared between files (9.6.5): written twice,
			// as the datasheet asks, which also restarts the byte rate.
			_opCount = 0;
			queueWrite(SCI_DECODE_TIME, 0);
			queueWrite(SCI_DECODE_TIME, 0);
			queuePending();
			runOps(After::Run, nowMs);
			break;
		}
		if (r == Req::Sine) {
			_req.store(Req::None);
			_sinePending = true;
			_up.store(false);
			enter(vs1053_init, nowMs);   // 10.12: tests start from a reset
			break;
		}
		if (r != Req::None) _req.store(Req::None);   // Stop or EndTest with nothing to stop
		if (_volPending.load() || _bassPending.load()) {
			_opCount = 0;
			queuePending();
			runOps(After::Idle, nowMs);
			break;
		}
		sleep(kIdleSleepMs);
		break;
	}

	case vs1053_run: {
		const Phase ph = _phase.load();
		const Req r = _req.load();
		if (r == Req::Stop) {
			_req.store(Req::None);
			if (ph == Phase::Playing) {
				// 10.5.2: endFillByte first (in case the file runs out while
				// cancelling), then SM_CANCEL.
				_phase.store(Phase::Cancel);
				_pendingResult = Result::Stopped;
				_cancelBytes = 0;
				_cancelStart = nowMs;
				_needModeCheck = false;
				_opCount = 0;
				queueWrite(SCI_WRAMADDR, kParamEndFillByte);
				queueRead(SCI_WRAM, &_fill);
				queueWrite(SCI_MODE, (uint16_t)(baseMode() | SM_CANCEL));
				runOps(After::Run, nowMs);
				break;
			}
		} else if (r == Req::EndTest) {
			_req.store(Req::None);
			if (ph == Phase::Sine && _outLen == 0) {
				memcpy(_chunk, kTestExit, 4);
				memset(_chunk + 4, 0, 4);
				_outLen = 8;
				_outKind = Out::Test;
				_phase.store(Phase::SineEnd);
			}
		} else if (r != Req::None && ph != Phase::Sine) {
			// Play or Sine while busy: play() and sineTest() refuse that; drop it.
			_req.store(Req::None);
		}

		if (_outLen == 0) {
			if (_needModeCheck) {
				_needModeCheck = false;
				_opCount = 0;
				queueRead(SCI_MODE, &_mode);
				runOps(After::CancelCheck, nowMs);
				break;
			}
			if (_volPending.load() || _bassPending.load()) {
				_opCount = 0;
				queuePending();
				runOps(After::Run, nowMs);
				break;
			}
			if (ph == Phase::Playing && (int32_t)(nowMs - _infoDue) >= 0) {
				_opCount = 0;
				queueRead(SCI_HDAT0, &_hdat0);
				queueRead(SCI_HDAT1, &_hdat1);
				queueRead(SCI_DECODE_TIME, &_dtime);
				queueRead(SCI_AUDATA, &_audata);
				runOps(After::Info, nowMs);
				break;
			}
			if (ph == Phase::Sine) {
				// The chip plays the sine by itself.
				sleep(kIdleSleepMs);
				break;
			}
			prepareChunk(nowMs);
			if (_state != vs1053_run || _outLen == 0) break;
			enter(vs1053_run, nowMs);   // the bus timeout counts from here, not from a wait for the source
		}
		if (!waitDreq(nowMs)) break;
		issued(this->sdiWrite(_chunk, _outLen), vs1053_sdi_wait, nowMs);
		break;
	}

	case vs1053_sdi_wait:
		if (landed(nowMs)) chunkLanded(nowMs);
		break;

	case vs1053_error:
		if (errorCleared(nowMs, kErrorBackoffMs)) enter(vs1053_init, nowMs);
		break;
	}
}
