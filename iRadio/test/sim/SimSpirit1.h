/*
 * SimSpirit1.h
 *
 *  A SPIRIT1 as an SPI slave, byte by byte, for spirit1_test,
 *  spirit1_ref_test (ST's own library on it) and the Davis ISS end to end
 *  test. What it models is what ST's library expects, not the datasheet
 *  (not read here):
 *   - the header: 0x00 addr write, 0x01 addr read, 0x80 cmd; the two
 *     status bytes (MC_STATE1, MC_STATE0) clocked out during it; register
 *     addresses auto-increment; 0xFF is the linear FIFO (96 bytes).
 *   - reset values: made up (non-zero where the drivers read-modify-write,
 *     so a write that should have kept a bit is caught).
 *   - states: commands take effect after a few MC_STATE reads (STANDBY,
 *     READY: 1 read of the old state; LOCKTX/LOCKRX: lockWonReads reads
 *     of LOCKWON). Commands given in a state that doesn't take them are
 *     counted (badCmds) and ignored. SRES and SDN reset everything.
 *   - the VCO calibration: with PROTOCOL2 bit 1 set, a lock writes a word
 *     to 0xE5 that depends on the frequency (made up), different for TX
 *     and RX; a TX checks RCO_VCO_CALIBR_IN1 holds the word for its own
 *     frequency (vcoOk), so a driver that doesn't calibrate after a hop
 *     is caught.
 *   - TX: from READY, the FIFO must hold the fixed length (PCKTLEN);
 *     the packet's frequency (SYNT, reference divider, crystal), bit rate,
 *     deviation and PA register are recorded; it lasts its bits at the bit
 *     rate (step(us) moves time), then IRQ_STATUS0 bit 2 (TX_DATA_SENT),
 *     nIRQ low if masked, READY. Reading IRQ_STATUS3..0 clears them.
 *     A short FIFO raises TX_FIFO_ERROR (bit 5) and goes back to READY.
 *   - The air: onTx (start, with the packet) and onTxEnd hooks.
 */
#ifndef SIMSPIRIT1_H_
#define SIMSPIRIT1_H_

#include <stdint.h>
#include <string.h>
#include <functional>
#include <vector>
#include "Spirit1Regs.h"
#include "iBlockTransport.h"
#include "SpiBlockTransport.h"

namespace sim {

class Spirit1 {
public:
	struct Packet {
		uint64_t startUs;
		uint32_t freqHz;
		uint32_t bitRate;
		uint32_t fdevHz;
		uint8_t  mod;            // MOD0 bits 6:4
		uint8_t  paReg;          // PA_POWER level max index's register
		uint8_t  preambleBytes, syncBytes;
		uint8_t  sync[4];        // SYNC4..1
		bool     vcoOk;
		std::vector<uint8_t> data;
		uint32_t airUs;
	};

	uint32_t xtalHz = 50000000;
	uint8_t  lockWonReads = 2;
	bool     lockFails = false;  // LOCKWON for ever
	bool     absent = false;     // MISO reads 0x00 (nothing there)
	bool     refuse = false;     // the bus refuses transfers
	bool     stuck = false;      // a transfer never finishes
	bool     neverSent = false;  // TX never finishes
	bool     stayTx = false;     // TX_DATA_SENT raised but the chip stays in TX
	bool     fifoErrorAtEnd = false;   // TX_FIFO_ERROR with TX_DATA_SENT, as the B-L475E-IOT01A's chip seemed to (2026-12-06)
	// TX_FIFO_ERROR this long before TX_DATA_SENT, the chip already READY:
	// a guess at what the board showed twice in 260 packets (2026-12-06:
	// IRQ_STATUS0 0x20 alone, MC_STATE READY, read on nIRQ's edge). 0: off.
	uint32_t fifoErrorLeadUs = 0;
	uint8_t  synthConfig1 = 0x5B;   // SYNTH_CONFIG1 after a reset: made up (bit 7, the reference divider, off)
	uint16_t deviceInfo = 0x0130;   // DEVICE_INFO1/0 after a reset: made up (version 0x30 is ST's SPIRIT_VERSION_3_0 guess)

	std::vector<Packet> sent;
	int badCmds = 0;
	int vcoCals = 0;
	std::vector<std::pair<uint8_t, uint8_t>> writes;   // every register write (addr, value), FIFO excluded
	std::function<void(const Packet&)> onTx;
	std::function<void(const Packet&)> onTxEnd;

	Spirit1() { reset(); }

	static uint8_t resetValue(uint8_t a) {
		// made up, except where ST's code needs a value (MC_STATE)
		switch (a) {
		case spirit::kAnaFuncConf0: return 0x83;
		case spirit::kPaPower0: return 0x07;
		case spirit::kFdev0: return 0x4D;   // bit 3 set: kept by ST's init
		case spirit::kAfc2: return 0x48;
		case spirit::kPcktFltOptions: return 0x70;
		case spirit::kProtocol2: return 0x06;
		case spirit::kProtocol1: return 0x20;
		case spirit::kRcoVcoCalibrIn1: return 0xC8;
		case spirit::kRcoVcoCalibrIn0: return 0xC8;
		case spirit::kDemConfig: return 0x37;
		case spirit::kXoRcoTest: return 0x29;
		case spirit::kMcState1: return 0x02;   // RX FIFO empty; the top 4 bits are 0 (ST's status check masks them)
		case 0x30: return 0x00;
		case 0x31: return 0x07;
		case 0x32: return 0x1E;
		case 0x33: return 0x20;
		default: return (uint8_t)(0x11 + a * 7);
		}
	}

	void reset() {
		for (int i = 0; i < 256; ++i) _r[i] = resetValue((uint8_t)i);
		for (int i = 0x90; i <= 0x93; ++i) _r[i] = 0;
		for (int i = 0xFA; i <= 0xFD; ++i) _r[i] = 0;
		_r[spirit::kSynthConfig1] = synthConfig1;
		_r[0xF0] = (uint8_t)(deviceInfo >> 8);
		_r[0xF1] = (uint8_t)deviceInfo;
		_fifo.clear();
		_state = spirit::kStateReady;
		_next = spirit::kStateReady;
		_pendingReads = 2;   // starting up
		_tx = false;
		_sdn = false;
	}

	void shutdown(bool on) {
		if (on && !_sdn) { _sdn = true; _tx = false; }
		else if (!on && _sdn) { reset(); }
	}
	bool isShutdown() const { return _sdn; }

	// Time moves (us).
	void step(uint64_t us) {
		_nowUs += us;
		if (_tx && fifoErrorLeadUs && !_leadDone && _nowUs + fifoErrorLeadUs >= _txEndUs) {
			_leadDone = true;
			_r[0xFD] |= spirit::kIrq0TxFifoError;
			if (!stayTx) { _state = _next = spirit::kStateReady; }
		}
		if (_tx && !neverSent && _nowUs >= _txEndUs) endTx();
	}
	uint64_t nowUs() const { return _nowUs; }

	bool nIrq() const {   // low (false) while a masked IRQ is pending
		for (int i = 0; i < 4; ++i) if (_r[0xFA + i] & _r[0x90 + i]) return false;
		return true;
	}
	uint8_t state() const { return _state; }
	uint8_t reg(uint8_t a) const { return _r[a]; }
	void setReg(uint8_t a, uint8_t v) { _r[a] = v; }
	size_t fifoCount() const { return _fifo.size(); }

	// The frequency the synthesizer is set to, as the chip would make it.
	uint32_t freqHz() const {
		uint32_t w = ((uint32_t)(_r[0x08] & 0x1F) << 21) | ((uint32_t)_r[0x09] << 13) | ((uint32_t)_r[0x0A] << 5) | (_r[0x0B] >> 3);
		const bool rd = _r[spirit::kSynthConfig1] & 0x80;
		return spirit::synthHz(w, xtalHz, rd);
	}
	// The calibration word this chip finds at a frequency: made up.
	static uint8_t vcoWord(uint32_t hz, bool tx) {
		const uint32_t k = (hz / 100000u) % 97u;
		return (uint8_t)((k + (tx ? 11 : 23)) & 0x7F);
	}

	// ---- SPI ----
	void select() { _pos = 0; }
	void deselect() {
		if (_sdn || absent) return;
		if (_pos == 2 && _hdr[0] == spirit::kHdrCommand) command(_hdr[1]);
		_pos = 0;
	}
	uint8_t xfer(uint8_t mosi) {
		if (_sdn || absent) return 0x00;
		uint8_t miso = 0;
		if (_pos < 2) {
			miso = _pos == 0 ? _r[0xC0] : mcState0();
			_hdr[_pos] = mosi;
			if (_pos == 1) _addr = mosi;
		} else if (_hdr[0] == spirit::kHdrWrite) {
			if (_addr == spirit::kLinearFifo) {
				if (_fifo.size() < spirit::kFifoSize) _fifo.push_back(mosi);
				else _r[0xFD] |= spirit::kIrq0TxFifoError;
			} else {
				writeReg(_addr++, mosi);
			}
		} else if (_hdr[0] == spirit::kHdrRead) {
			miso = readReg(_addr);
			if (_addr != spirit::kLinearFifo) ++_addr;
		}
		++_pos;
		return miso;
	}

private:
	uint8_t mcState0() const { return (uint8_t)((_state << 1) | 0x01); }

	void writeReg(uint8_t a, uint8_t v) {
		writes.push_back(std::make_pair(a, v));
		if (a >= 0xC0 && a <= 0xC1) return;          // read only
		if (a >= 0xF0) return;
		_r[a] = v;
	}

	uint8_t readReg(uint8_t a) {
		if (a == 0xC1 || a == 0xC0) {
			if (a == 0xC1) settle();
			_r[0xC1] = mcState0();
			return _r[a];
		}
		if (a >= 0xFA && a <= 0xFD) {
			const uint8_t v = _r[a];
			_r[a] = 0;   // read clears
			return v;
		}
		if (a == spirit::kLinearFifoStatus1) return (uint8_t)_fifo.size();
		return _r[a];
	}

	// An MC_STATE read: a state change asked for lands after a few.
	void settle() {
		if (_state == _next) return;
		if (_pendingReads > 0) { --_pendingReads; return; }
		_state = _next;
		if (_state == spirit::kStateLock) calibrate();
	}

	void go(uint8_t st, uint8_t reads) { _next = st; _pendingReads = reads; }

	void calibrate() {
		if (!(_r[spirit::kProtocol2] & spirit::kProtocol2VcoCal)) return;
		++vcoCals;
		_r[spirit::kRcoVcoCalibrOut0] = (uint8_t)((_r[spirit::kRcoVcoCalibrOut0] & 0x80) | vcoWord(freqHz(), _lockTx));
	}

	bool settled() const { return _state == _next; }

	void command(uint8_t c) {
		using namespace spirit;
		const uint8_t s = settled() ? _state : 0xFF;   // a command while changing state: refused
		switch (c) {
		case kCmdStandby:
			if (s == kStateReady) go(kStateStandby, 1); else ++badCmds;
			break;
		case kCmdReady:
			if (s == kStateStandby || s == kStateSleep || s == kStateLock || s == kStateReady || s == kStateRx) go(kStateReady, 1);
			else ++badCmds;
			break;
		case kCmdLockTx:
		case kCmdLockRx:
			if (s == kStateReady) {
				_lockTx = c == kCmdLockTx;
				_state = kStateLockWon;   // straight away, then LOCK after lockWonReads
				_next = lockFails ? kStateLockWon : kStateLock;
				_pendingReads = lockWonReads;
			} else ++badCmds;
			break;
		case kCmdTx:
			if (s == kStateReady || s == kStateLock) startTx(); else ++badCmds;
			break;
		case kCmdSleep:
			if (s == kStateReady) go(kStateSleep, 1); else ++badCmds;
			break;
		case kCmdSabort:
			_tx = false; go(kStateReady, 1);
			break;
		case kCmdSres:
			reset();
			break;
		case kCmdFlushTxFifo:
			_fifo.clear();
			break;
		case kCmdFlushRxFifo:
			break;
		default:
			++badCmds;
			break;
		}
	}

	void startTx() {
		using namespace spirit;
		const uint16_t len = (uint16_t)((_r[kPcktLen1] << 8) | _r[kPcktLen1 + 1]);
		if (_fifo.size() < len || len == 0) {
			_r[0xFD] |= kIrq0TxFifoError;
			_fifo.clear();
			return;
		}
		Packet p;
		p.startUs = _nowUs;
		p.freqHz = freqHz();
		const bool digDiv = !(_r[kXoRcoTest] & 0x08);
		p.bitRate = datarateBps(_r[kMod1], (uint8_t)(_r[kMod0] & 0x0F), xtalHz, digDiv);
		p.fdevHz = fdevHz((uint8_t)(_r[kFdev0] & 0x07), (uint8_t)(_r[kFdev0] >> 4), xtalHz);
		p.mod = (uint8_t)(_r[kMod0] & 0x70);
		p.paReg = _r[kPaPower8 + 7 - (_r[kPaPower0] & 0x07)];
		p.preambleBytes = (uint8_t)(((_r[0x32] >> 3) & 0x1F) + 1);
		p.syncBytes = (uint8_t)(((_r[0x32] >> 1) & 0x03) + 1);
		for (int i = 0; i < 4; ++i) p.sync[i] = _r[kSync4 + i];
		p.vcoOk = (_r[kRcoVcoCalibrIn1] & 0x7F) == vcoWord(p.freqHz, true);
		p.data.assign(_fifo.begin(), _fifo.begin() + len);
		_fifo.erase(_fifo.begin(), _fifo.begin() + len);
		const uint32_t bits = 8u * (p.preambleBytes + p.syncBytes + len);
		p.airUs = (uint32_t)((uint64_t)bits * 1000000u / (p.bitRate ? p.bitRate : 1));
		_state = _next = kStateTx;
		_pendingReads = 0;
		_tx = true;
		_leadDone = false;
		_txEndUs = _nowUs + p.airUs;
		sent.push_back(p);
		if (onTx) onTx(sent.back());
	}

	void endTx() {
		_tx = false;
		_r[0xFD] |= spirit::kIrq0TxDataSent;
		if (fifoErrorAtEnd) _r[0xFD] |= spirit::kIrq0TxFifoError;
		if (!stayTx) { _state = _next = spirit::kStateReady; }
		if (onTxEnd) onTxEnd(sent.back());
	}

	uint8_t _r[256];
	std::vector<uint8_t> _fifo;
	uint8_t _state = 0, _next = 0, _pendingReads = 0;
	bool _lockTx = false;
	bool _tx = false;
	bool _leadDone = false;
	bool _sdn = false;
	uint64_t _nowUs = 0, _txEndUs = 0;
	uint8_t _hdr[2] = {0, 0};
	uint8_t _addr = 0;
	uint16_t _pos = 0;
};

// A bare iBlockTransport straight onto the chip.
class Spirit1Bus : public iBlockTransport {
public:
	explicit Spirit1Bus(Spirit1& c) : chip(c) {}
	bool beginWrite(const uint8_t* h, uint8_t hl, const uint8_t* d, size_t n) override { return go(h, hl, d, nullptr, n); }
	bool beginRead(const uint8_t* h, uint8_t hl, uint8_t* d, size_t n) override { return go(h, hl, nullptr, d, n); }
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	int failNext = 0;
	int transfers = 0;
private:
	bool go(const uint8_t* h, uint8_t hl, const uint8_t* w, uint8_t* r, size_t n) {
		if (busy || chip.refuse || hl > kMaxHeaderLen || (hl == 0 && n == 0)) return false;
		++transfers;
		chip.select();
		for (uint8_t i = 0; i < hl; ++i) chip.xfer(h[i]);
		for (size_t i = 0; i < n; ++i) {
			const uint8_t m = chip.xfer(w ? w[i] : 0x00);
			if (r) r[i] = m;
		}
		chip.deselect();
		failed = failNext > 0;
		if (failNext > 0) --failNext;
		busy = true;
		polls = 1;
		return true;
	}
	Spirit1& chip;
	mutable bool busy = false;
	mutable int polls = 0;
	bool failed = false;
};

// The real SpiBlockTransport, its HAL calls onto the chip.
static int g_spirit1SpiBus;
class Spirit1Spi : public SpiBlockTransport {
public:
	explicit Spirit1Spi(Spirit1& c) : SpiBlockTransport(&g_spirit1SpiBus, nullptr, 0, nullptr), chip(c) {}
	int transfers = 0;
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) chip.xfer(tx[i]);
		BusTransport::onTransferComplete(&g_spirit1SpiBus, false);
		return true;
	}
	bool halReceive(uint8_t* rx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) rx[i] = chip.xfer(0x00);
		BusTransport::onTransferComplete(&g_spirit1SpiBus, false);
		return true;
	}
	void halCsLow() override { ++transfers; chip.select(); }
	void halCsHigh() override { chip.deselect(); }
private:
	Spirit1& chip;
};

struct Spirit1Pins : spirit::iPins {
	explicit Spirit1Pins(Spirit1& c) : chip(c) {}
	void shutdown(bool on) override { ++toggles; chip.shutdown(on); }
	int toggles = 0;
	Spirit1& chip;
};

} // namespace sim

#endif /* SIMSPIRIT1_H_ */
