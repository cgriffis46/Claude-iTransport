/*
 * spirit1.h
 *
 *  ST SPIRIT1 sub-GHz transceiver (the SPSGRF-915 module on the
 *  B-L475E-IOT01A, 50 MHz crystal) as a non-blocking transmitter of
 *  fixed-length FSK/GFSK packets on any frequency of the high band
 *  (779-956 MHz), frequency changed packet by packet: what a frequency
 *  hopping transmitter (a simulated Davis ISS) needs. No receive yet.
 *
 *    MyPins pins;                                    // SDN (spirit::iPins)
 *    spirit1_param_t p = spirit1_default_param(&pins);
 *    spirit1<Stm32HalSpiBlockTransport> radio(p, &hspi3, CS_GPIO_Port, CS_Pin);
 *    ...
 *    radio.main(HAL_GetTick());                      // in the loop
 *    if (radio.ready()) radio.load(freqHz, frame, len);   // early
 *    if (radio.armed() && due) radio.fire();         // on time: TX strobe only
 *    if (radio.takeSent(&ms)) ...
 *
 *  load() does everything that takes time (the frequency with ST's VCO
 *  calibration, the length, the FIFO) and leaves the chip in READY with
 *  the packet waiting; fire() is one command transfer, so a packet goes
 *  out a fixed delay after it. The frequency's VCO calibration is ST's
 *  SpiritManagementWaVcoCalibration() (LOCKTX and LOCKRX, the words
 *  written back), run each time the frequency changes, as ST's
 *  SpiritRadioSetFrequencyBase() does by default.
 *
 *  Startup follows ST's application and library (STM32CubeL4's
 *  B-L475E-IOT01A SubGhz example, spsgrf.c): SDN cycled (or SRES without
 *  the pin), READY awaited, DEVICE_INFO read (0x00 0x00 or 0xFF 0xFF:
 *  no chip), SpiritRadioInit() (the Vtune workaround, STANDBY, the
 *  digital divider, READY, the IF offsets, crystal flag, channel space,
 *  modulation, deviation, channel filter, AFC, the IQC words, the
 *  frequency), the PA (SpiritRadioSetPALeveldBm(7, power),
 *  SetPALevelMaxIndex(7)), SpiritPktBasicInit() (no address, no control
 *  field, the preamble and sync lengths given, fixed length, no CRC,
 *  whitening or FEC), GPIO3 as nIRQ, the IRQ mask TX_DATA_SENT. The first
 *  TX applies ST's SpiritManagementWaCmdStrobeTx() (CWC 0, 0xA9 = 0x11,
 *  PM_CONFIG1 = 0x20). spirit1_ref_test runs ST's code on the same
 *  simulated chip and compares every register.
 *
 *  Not from the datasheet (not downloadable here): ST's library is the
 *  reference. Unverified: the order the chip sends FIFO bytes (MSB first
 *  is assumed, as ST's and every FSK chip's examples imply), which
 *  frequency a '1' is sent on, that the chip goes back to READY by itself
 *  after a packet (checked: it must, or the packet fails), the SPIRIT1's
 *  timing (the simulator's is made up).
 */
#ifndef SPIRIT1_H_
#define SPIRIT1_H_

#include <stdint.h>
#include <string.h>
#include <type_traits>
#include "SensorStateMachine.h"
#include "iBlockTransport.h"
#include "Spirit1Regs.h"

typedef enum spirit1_state_t {
	spirit1_init = 0,
	spirit1_sdn_hold,        // SDN high (shut down)
	spirit1_sdn_wait,        // SDN low: the chip starts
	spirit1_ops,             // the queued transfers, one each
	spirit1_wait_ops,
	spirit1_check_id,        // DEVICE_INFO and SYNTH_CONFIG1 have landed: SpiritRadioInit()
	spirit1_base,            // then its frequency (with the VCO calibration)
	spirit1_config,          // then the PA, the packet format and the IRQs
	spirit1_idle,            // READY, nothing loaded
	spirit1_armed,           // READY, a packet in the FIFO: waiting for fire()
	spirit1_tx_wait,         // the TX strobe went: wait for TX_DATA_SENT
	spirit1_tx_check,        // IRQ_STATUS has landed
	spirit1_error
} spirit1_state_t;

typedef struct spirit1_param_t {
	spirit::iPins* pins;     // SDN; nullptr: a soft reset (SRES) instead
	uint32_t xtalHz;         // 50 MHz on the SPSGRF modules
	uint32_t baseHz;         // the frequency set at startup (high band)
	uint32_t bitRate;        // bits/s
	uint32_t fdevHz;         // frequency deviation
	uint32_t chFltHz;        // receive channel filter (written as ST's init does)
	spirit::Mod mod;
	float    powerDbm;       // PA level 7 (ST's curve: 11.6 in its example; about 13 at most)
	uint8_t  preambleBytes;  // 1..32 (the chip's own 1010... preamble)
	uint8_t  syncBytes;      // 1..4
	uint32_t syncWord;       // ST's lSyncWords: the top syncBytes bytes are used (SYNC1 = bits 31:24)
	uint8_t  payloadLen;     // fixed length, 1..96 (the FIFO)
	bool     irqPin;         // onIrq() is called from GPIO3's falling edge (nIRQ)
	uint8_t  pollMs;         // IRQ status polled this often while sending (also a backstop with irqPin)
} spirit1_param_t;

inline spirit1_param_t spirit1_default_param(spirit::iPins* pins) {
	spirit1_param_t p;
	p.pins = pins;
	p.xtalHz = 50000000;
	p.baseHz = 915000000;
	p.bitRate = 38400;
	p.fdevHz = 20000;
	p.chFltHz = 100000;
	p.mod = spirit::Mod::Fsk;
	p.powerDbm = 11.6f;
	p.preambleBytes = 4;
	p.syncBytes = 4;
	p.syncWord = 0x88888888;
	p.payloadLen = 20;
	p.irqPin = false;
	p.pollMs = 1;
	return p;
}

typedef struct spirit1_stats_t {
	uint32_t sent;
	uint32_t vcoCals;        // frequency changes (each with ST's VCO calibration)
	uint32_t faults;
	uint32_t lockFails;      // LOCKWON more than 5 times while calibrating
	uint8_t  partNumber, version;   // DEVICE_INFO1/0
	uint8_t  vcoTx, vcoRx;   // the last calibration's words
	uint32_t txFifoErrors;   // TX_FIFO_ERROR raised with TX_DATA_SENT (the packet went; counted, not a fault)
	// the last fault: the state it was in (spirit1_state_t), the op being
	// run (its index, kind and register: ops only), MC_STATE0 last read and
	// IRQ_STATUS0 last read
	uint8_t  failState, failOp, failOpKind, failAddr, failMc, failIrq0;
} spirit1_stats_t;

template <typename TTransport>
class spirit1 : public SensorStateMachine<TTransport, spirit1_state_t> {
	static_assert(std::is_base_of<iBlockTransport, TTransport>::value,
		"spirit1 needs an iBlockTransport (SpiBlockTransport, ...)");
	using Base = SensorStateMachine<TTransport, spirit1_state_t>;

public:
	static constexpr uint32_t kBusTimeoutMs = 100;
	static constexpr uint32_t kErrorBackoffMs = 1000;
	static constexpr uint32_t kShutdownMs = 2;       // SDN held high (at least a tick)
	static constexpr uint32_t kStateTimeoutMs = 20;  // a state change asked for (ST waits for ever)
	static constexpr uint32_t kTxMarginMs = 50;
	static constexpr uint8_t  kLockWonMax = 5;       // ST: the sixth LOCKWON is a failure
	static constexpr uint32_t kIdleSleepMs = 100;

	template <typename... TArgs>
	explicit spirit1(const spirit1_param_t& param, TArgs&&... transportArgs);

	void main(uint32_t nowMs);

	// READY with nothing loaded: load() takes a packet.
	bool ready() const { return this->_state == spirit1_idle && !_loadReq; }
	// load() done: fire() sends it at once.
	bool armed() const { return this->_state == spirit1_armed && !_fireReq && !_unloadReq; }
	bool sending() const { return _fireReq || this->_state == spirit1_tx_wait || this->_state == spirit1_tx_check; }
	bool failed() const { return this->_state == spirit1_error; }

	// Prepares a packet of param.payloadLen bytes on freqHz (copied).
	// False unless ready(), or the frequency isn't in the high band.
	bool load(uint32_t freqHz, const uint8_t* data, uint8_t len);
	// The TX strobe, issued by the next main(). False unless armed().
	bool fire();
	// Drops a loaded packet (the FIFO is flushed by the next load()).
	// False unless armed().
	bool unload() {
		if (!armed()) return false;
		_unloadReq = true;
		wake();
		return true;
	}
	// True once per packet sent; *firedMs: when its TX strobe landed.
	bool takeSent(uint32_t* firedMs);

	// From GPIO3's falling edge. Safe in an interrupt.
	void onIrq() { _irqPending = true; wake(); }

	uint32_t frequency() const { return _freqHz; }   // what the synthesizer is set to (0 before startup)
	const spirit1_stats_t& stats() const { return _st; }
	const spirit1_param_t& param() const { return _param; }

	// What load() will set: the synthesizer's frequency for freqHz.
	// With a 50 MHz crystal and the divider off, ST's calibration sets it
	// through the divider and back, so it can be a step (64 Hz) further off.
	uint32_t actualHz(uint32_t freqHz) const {
		using namespace spirit;
		const uint32_t x = _param.xtalHz;
		uint32_t f = synthHz(synthWord(freqHz, x, _refDiv), x, _refDiv);
		if (x > kDoubleXtalThr && !_refDiv) {
			f = synthHz(synthWord(f, x, true), x, true);
			f = synthHz(synthWord(f, x, false), x, false);
		}
		return f;
	}

protected:
	void onFail() override;
	// Called from onIrq() and fire(). An OS version wakes the thread.
	virtual void wake() {}

private:
	// Write: data from v[] (or ptr) to addr. Read: n bytes from addr into
	// dst. Cmd: a command strobe. Rmw: read addr, clear v[0], set v[1]
	// (or *setFrom & v[0]), write. Wait: MC_STATE polled until v[0].
	enum class OpKind : uint8_t { Write, Read, Cmd, Rmw, Wait };
	struct Op {
		OpKind kind;
		uint8_t addr;
		uint8_t v[8];
		uint8_t len;
		const uint8_t* ptr;
		uint8_t* dst;
		const uint8_t* setFrom;
	};

	void opsClear() { _opCount = 0; _opPos = 0; _rmwPhase = 0; _opOverflow = false; }
	Op* add(OpKind k);
	void write(uint8_t addr, const uint8_t* v, uint8_t n);
	void write1(uint8_t addr, uint8_t v) { write(addr, &v, 1); }
	void read(uint8_t addr, uint8_t* dst, uint8_t n);
	void cmd(uint8_t c);
	void rmw(uint8_t addr, uint8_t clear, uint8_t set, const uint8_t* setFrom = nullptr);
	void waitState(uint8_t st);
	void runOps(spirit1_state_t after, uint32_t nowMs);
	bool issueOp(const Op& o);

	void queueRadioInit();
	void queueConfig();
	void queueSetFrequencyBase(uint32_t hz, bool refDiv);
	void queueFrequency(uint32_t hz);
	void queueLoad();

	spirit1_param_t _param;

	Op      _ops[36];   // a load (the frequency with its calibration, the FIFO) takes 29
	uint8_t _opCount = 0, _opPos = 0;
	bool    _opOverflow = false;
	uint8_t _rmwPhase = 0, _rmwIn = 0, _rmwOut = 0;
	uint8_t _lockWon = 0;
	uint32_t _waitStartMs = 0;
	spirit1_state_t _afterOps = spirit1_idle;

	bool     _refDiv = false;      // SYNTH_CONFIG1 bit 7 as startup found it (restored after each calibration)
	uint32_t _freqHz = 0;          // the requested frequency the synthesizer holds
	bool     _txWaDone = false;    // ST's SpiritManagementWaCmdStrobeTx() has run

	volatile bool _loadReq = false;
	volatile bool _fireReq = false;
	volatile bool _unloadReq = false;
	uint32_t _loadHz = 0;
	uint8_t  _tx[spirit::kFifoSize];
	uint8_t  _pcktLen[2];

	uint32_t _firedMs = 0;
	bool     _fifoErrSeen = false;   // TX_FIFO_ERROR read in this TX, TX_DATA_SENT not yet
	uint32_t _lastPollMs = 0;
	bool     _sent = false;
	uint32_t _sentMs = 0;

	uint8_t _info[2];
	uint8_t _synthCfg1[1];
	uint8_t _mc[2];
	uint8_t _irq[4];
	uint8_t _vcoTx = 0, _vcoRx = 0;

	volatile bool _irqPending = false;
	spirit1_stats_t _st = {};
};

#include "../src/spirit1.tpp"

#endif /* SPIRIT1_H_ */
