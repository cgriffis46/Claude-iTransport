/*
 * sx126x.h
 *
 *  A LoRa radio: Semtech SX1262 (and SX1268, LLCC68 within its spreading
 *  factors, the STM32WL's radio), in LoRa mode. Non-blocking, on
 *  SensorStateMachine like the other drivers, and an iLoRaRadio like
 *  rfm95, so the LoRaWAN MAC and the MeshCore node run on it unchanged.
 *  sx126x<TTransport> inherits its transport, an iBlockTransport (every
 *  SX126x access is an opcode and a few header bytes, then data):
 *
 *      MyPins pins;                                   // BUSY, NRESET (sx126::iPins)
 *      sx126x_param_t p = sx126x_default_param(&pins);
 *      p.tcxo = sx126::Tcxo::V1_8;                   // a TCXO powered from DIO3
 *      sx126x<Stm32HalSpiBlockTransport> radio(p, &hspi1, LORA_CS_GPIO_Port, LORA_CS_Pin, spi1Mutex);
 *
 *  It is used exactly as rfm95 (see rfm95.h): transmit(), receive() with
 *  a symbol timeout (RX single) or 0 (RX continuous), standby(),
 *  powerDown(), and the events from takeEvent(), each stamped with the
 *  time it happened (setClock(), or the nowMs given to main()). With
 *  param.dio1Interrupt, onDio1() from DIO1's rising edge stamps TxDone,
 *  RxDone and the timeouts at once; otherwise the IRQ status is polled
 *  every param.pollMs.
 *
 *  What differs from the SX1276 is underneath:
 *   - Commands, not registers, and the BUSY pin: before every transfer
 *     the driver waits for BUSY to be low (a few re-checks, then 1 ms
 *     sleeps, failing after kBusyTimeoutMs). A sleeping chip holds BUSY
 *     high; it is woken by a transfer that doesn't wait for it.
 *   - The board: a TCXO powered from DIO3 (param.tcxo; RAK4631 and most
 *     modules have one), an RF switch driven by DIO2 (param.dio2RfSwitch)
 *     or by the board's own pins (iPins::rfSwitch()), the DC-DC regulator
 *     or the LDO, NRESET (iPins::reset()).
 *   - The sync word is given as the SX1276's one byte (0x12 private and
 *     MeshCore, 0x34 LoRaWAN) and written as the SX126x's two (0x1424,
 *     0x3444), so an SX1276 and an SX1262 with the same param.syncWord
 *     hear each other.
 *   - The RX single timeout is at most 248 symbols (LoRaMac-node's
 *     limit for SetLoRaSymbNumTimeout); a longer one is cut to 248.
 *
 *  Startup: NRESET (if iPins can), BUSY low, the version string at 0x0320
 *  must start "SX126"; then standby, the TCXO, the regulator, LoRa, a
 *  full calibration, no device errors, DIO2, the buffers, the IRQ mask,
 *  the sync word, the TX clamp workaround; a read back of the chip mode
 *  and the sync word. powerDown() is a cold sleep: the next request
 *  wakes the chip and runs the startup again (without the reset).
 *
 *  Each request sends its whole configuration (frequency, image
 *  calibration when the band changes, modulation and packet parameters,
 *  power or RX gain), as rfm95 does. Three of the datasheet's workarounds
 *  read a register and write it back changed (Semtech's and RadioLib's
 *  code do the same): TX clamping (15.2, once at startup), 500 kHz
 *  modulation quality (15.1, every TX) and inverted IQ (15.4, every RX).
 *  The implicit header timeout workaround (15.3) is not needed: the
 *  driver only uses the explicit header (RadioLib applies it only to
 *  implicit headers; LoRaMac-node to every RX single).
 *
 *  Commands and values from Semtech's LoRaMac-node v4.7.0 and RadioLib
 *  (see SX126xCmds.h), not from the datasheet, which could not be
 *  downloaded here. Not run against a radio.
 */

#ifndef SX126X_H_
#define SX126X_H_

#include <stdint.h>
#include <string.h>
#include <type_traits>
#include <utility>
#include "iBlockTransport.h"
#include "SensorStateMachine.h"
#include "iClock.h"
#include "SX126xCmds.h"
#include "LoRaPhy.h"
#include "iLoRaRadio.h"

namespace sx126 {

// The board around the chip: the pins that aren't the SPI bus.
// Implemented per platform (a Zephyr gpio_dt_spec, an STM32 HAL pin, the
// STM32WL's RFBUSYS flag); the driver holds a pointer to it, which must
// outlive the driver.
class iPins {
public:
	virtual ~iPins() {}
	// BUSY is high: the chip can't take a command.
	virtual bool busy() const = 0;
	// Drive NRESET low (true) or let it go (false). A board without
	// NRESET wired says false from canReset(), and startup goes straight
	// to waiting for BUSY.
	virtual bool canReset() const { return false; }
	virtual void reset(bool asserted) { (void)asserted; }
	// The RF switch, on boards whose switch isn't driven by DIO2 (RXEN /
	// TXEN pins on Ebyte E22 modules, say). Called just before TX and RX
	// start, and with Off when the radio stops.
	enum class RfPath : uint8_t { Off, Rx, Tx };
	virtual void rfSwitch(RfPath path) { (void)path; }
};

} // namespace sx126

typedef enum sx126x_state_t {
	sx126x_init = 0,
	sx126x_reset_hold,          // NRESET low
	sx126x_reset_wait,          // NRESET released: wait for BUSY to fall
	sx126x_read_version,
	sx126x_check_version,
	sx126x_ops,                 // the queued transfers, one each (waiting for BUSY first)
	sx126x_wait_ops,
	sx126x_check_startup,       // the read-backs: device errors, chip mode, sync word
	sx126x_idle,                // standby (or asleep), waiting for a request
	sx126x_tx_wait,             // transmitting: wait for TxDone
	sx126x_rx_wait,             // receiving: wait for RxDone or Timeout
	sx126x_check_irq,           // GetIrqStatus has landed (and been cleared)
	sx126x_fetch_packet,        // buffer status and packet status have landed: read the packet
	sx126x_deliver,             // the packet has landed
	sx126x_error
} sx126x_state_t;

typedef struct sx126x_param_t {
	sx126::iPins* pins;    // required
	uint8_t syncWord;       // as the SX1276's: 0x34 public LoRaWAN (TTN), 0x12 private (MeshCore)
	sx126::Tcxo tcxo;      // the voltage DIO3 gives a TCXO, or None for a crystal
	uint8_t tcxoStartMs;    // how long the TCXO takes to start (the chip waits this long)
	bool    dio2RfSwitch;   // DIO2 drives the RF switch (high in TX)
	bool    dcdc;           // the DC-DC regulator (the module has its inductor), else the LDO
	bool    rxBoosted;      // RX boosted gain: about 3 dB more sensitive, about 2 mA more
	uint8_t currentLimitMa; // PA over-current limit, 2.5 mA steps, up to 140
	int8_t  maxPowerDbm;    // transmit power is held at or below this (the SX1262 allows +22)
	bool    dio1Interrupt;  // onDio1() is called from DIO1's rising edge
	uint8_t pollMs;         // how often the IRQ status is read while waiting (also a backstop with interrupts)
} sx126x_param_t;

inline sx126x_param_t sx126x_default_param(sx126::iPins* pins) {
	sx126x_param_t p;
	p.pins = pins;
	p.syncWord = 0x34;
	p.tcxo = sx126::Tcxo::None;
	p.tcxoStartMs = 5;
	p.dio2RfSwitch = false;
	p.dcdc = true;
	p.rxBoosted = false;
	p.currentLimitMa = 140;
	p.maxPowerDbm = 22;
	p.dio1Interrupt = false;
	p.pollMs = 2;
	return p;
}

typedef struct sx126x_stats_t {
	uint32_t txDone, rxDone, rxTimeouts, crcErrors, headerErrors;
	uint32_t eventsDropped;  // a packet arrived with both event slots full
	uint32_t faults;
	uint32_t busyWaits;      // times a command found BUSY high and had to sleep
} sx126x_stats_t;

template <typename TTransport>
class sx126x : public SensorStateMachine<TTransport, sx126x_state_t>, public lora::iLoRaRadio {
	static_assert(std::is_base_of<iBlockTransport, TTransport>::value,
		"sx126x needs an iBlockTransport (SpiBlockTransport, ...)");
	using Base = SensorStateMachine<TTransport, sx126x_state_t>;

public:
	static constexpr uint32_t kBusTimeoutMs = 100;
	static constexpr uint32_t kErrorBackoffMs = 1000;
	static constexpr uint32_t kBusyTimeoutMs = 100;  // BUSY high this long is a fault (calibration takes ~4 ms)
	static constexpr uint8_t  kBusySpins = 4;        // BUSY re-checks without sleeping (most commands take microseconds)
	static constexpr uint32_t kResetMs = 2;          // NRESET held low (rounded up a tick: at least 1 ms)
	static constexpr uint32_t kTxMarginMs = 200;
	static constexpr uint32_t kRxMarginMs = 100;
	static constexpr uint32_t kIdleSleepMs = 100;
	static constexpr uint8_t  kMaxPayload = 255;
	static constexpr uint16_t kMaxRxSymbols = 248;
	static constexpr uint8_t  kEvents = 2;
	// The IRQs the chip reports, and those that raise DIO1.
	static constexpr uint16_t kIrqMask = sx126::kIrqTxDone | sx126::kIrqRxDone | sx126::kIrqHeaderValid |
	                                     sx126::kIrqHeaderError | sx126::kIrqCrcError | sx126::kIrqTimeout;
	static constexpr uint16_t kDio1Mask = sx126::kIrqTxDone | sx126::kIrqRxDone | sx126::kIrqHeaderError | sx126::kIrqTimeout;

	template <typename... TArgs>
	explicit sx126x(const sx126x_param_t& param, TArgs&&... transportArgs);

	void main(uint32_t nowMs) override;

	// Requests, as rfm95's. False if the radio is busy (still starting,
	// transmitting, in an RX single, in the error state, or a request is
	// already waiting) or the request is invalid. RX continuous takes a
	// new request. The payload is copied.
	bool transmit(const lora::Config& cfg, const uint8_t* data, uint8_t len) override;
	bool receive(const lora::Config& cfg, uint16_t timeoutSymbols) override;
	bool standby() override;
	// Cold sleep (the chip forgets its configuration) until the next request.
	bool powerDown() override;

	bool ready() const { return this->_state == sx126x_idle && _req == Req::None; }
	bool accepting() const override { return _req == Req::None && (this->_state == sx126x_idle || receivingContinuous()); }
	bool receivingContinuous() const { return _rxContinuous && this->_state >= sx126x_rx_wait && this->_state < sx126x_error; }
	bool asleep() const { return _asleep; }

	bool takeEvent(lora::Event* e, uint8_t* buf, uint8_t cap) override;

	// From DIO1's rising edge. Safe in an interrupt (iClock::now() is).
	void onDio1(uint32_t nowMs) { stampIrq(nowMs); }

	void setClock(iClock* clock) { _clock = clock; }
	uint32_t ticksPerSecond() const override { return _clock ? _clock->ticksPerSecond() : 1000u; }
	uint32_t now(uint32_t nowMs) const override { return nowTicks(nowMs); }
	int8_t maxPowerDbm() const override { return _param.maxPowerDbm < 22 ? _param.maxPowerDbm : 22; }
	// In RX continuous, a valid header seen at the last read of the IRQ
	// status and no RxDone yet.
	bool channelBusy() const override { return _rxBusy && receivingContinuous(); }
	// A request waiting, or anything but waiting (idle, TX, RX, backoff).
	bool busy() const override {
		const sx126x_state_t s = this->_state;
		return _req != Req::None || (s != sx126x_idle && s != sx126x_tx_wait && s != sx126x_rx_wait && s != sx126x_error);
	}

	const sx126x_stats_t& stats() const { return _st; }

protected:
	void onFail() override;
	// Called from onDio1(). An OS version wakes the thread.
	virtual void wake() {}
	bool irqPending() const { return _irqPending; }

private:
	// A queued transfer. Cmd: header (opcode, address...) then data from
	// v[] or ptr. Read: header, then len bytes into dst. Rmw: read the
	// register at hdr[1..2], clear v[0], set v[1], write it back. Wake:
	// a GetStatus that doesn't wait for BUSY (a sleeping chip holds it high).
	enum class OpKind : uint8_t { Cmd, Read, Rmw, Wake };
	struct Op {
		OpKind kind;
		uint8_t hdr[4];
		uint8_t hdrLen;
		uint8_t v[9];
		uint8_t len;
		const uint8_t* ptr;
		uint8_t* dst;
	};
	enum class Req : uint8_t { None, Tx, Rx, Standby, Sleep };

	void opsClear() { _opCount = 0; _opPos = 0; _rmwPhase = 0; }
	Op* add(OpKind k);
	void cmd(uint8_t opcode, const uint8_t* params, uint8_t n);
	void cmd0(uint8_t opcode) { cmd(opcode, nullptr, 0); }
	void cmd1(uint8_t opcode, uint8_t a) { cmd(opcode, &a, 1); }
	void cmd2(uint8_t opcode, uint8_t a, uint8_t b) { const uint8_t p[2] = {a, b}; cmd(opcode, p, 2); }
	void writeReg(uint16_t addr, const uint8_t* v, uint8_t n);
	void readReg(uint16_t addr, uint8_t* dst, uint8_t n);
	void readCmd(uint8_t opcode, uint8_t* dst, uint8_t n);   // opcode, a status byte, then n bytes
	void rmw(uint16_t addr, uint8_t clear, uint8_t set);
	void clearIrq(uint16_t flags) { cmd2(sx126::kCmdClearIrqStatus, (uint8_t)(flags >> 8), (uint8_t)flags); }
	void runOps(sx126x_state_t after, uint32_t nowMs);
	bool chipReady(uint32_t nowMs);
	bool issueOp(const Op& o);

	void queueStartup();
	void queueModem(const lora::Config& c, bool forTx, uint8_t payloadLen);
	void startRequest(uint32_t nowMs);
	void stampIrq(uint32_t nowMs) {
		_irqTicks = _clock ? _clock->now() : nowMs;
		_irqPending = true;
		wake();
	}
	uint32_t nowTicks(uint32_t nowMs) const { return _clock ? _clock->now() : nowMs; }
	void push(lora::EventKind k, uint32_t ticks, int16_t rssi, int8_t snr, uint8_t len);
	bool waitIrq(uint32_t nowMs, uint32_t deadlineMs);
	void endRx(uint32_t nowMs);
	void rf(sx126::iPins::RfPath p) { if (_param.pins) _param.pins->rfSwitch(p); }

	sx126x_param_t _param;

	Op      _ops[20];
	uint8_t _opCount = 0, _opPos = 0;
	uint8_t _rmwPhase = 0, _rmwIn = 0, _rmwOut = 0;
	sx126x_state_t _afterOps = sx126x_idle;
	uint8_t  _busySpins = 0;
	uint32_t _busySinceMs = 0;

	// The request.
	Req          _req = Req::None;
	lora::Config _cfg;
	uint16_t     _rxSymbols = 0;
	bool         _rxContinuous = false;
	uint8_t      _tx[kMaxPayload];
	uint8_t      _txLen = 0;
	uint32_t     _startMs = 0;
	uint32_t     _deadlineMs = 0;
	uint32_t     _lastPollMs = 0;
	bool         _rxBusy = false;
	uint32_t     _rxBusySinceMs = 0;
	uint8_t      _calBand[2] = {0, 0};   // the last image calibration (0, 0: none since startup)
	bool         _asleep = false;
	bool         _armStart = false;      // the queued transfers start a TX/RX: time it from their end
	sx126x_state_t _waitState = sx126x_idle;   // tx_wait or rx_wait, while the IRQ status is read

	// What the chip said.
	uint8_t  _ver[8];
	uint8_t  _devErr[2];
	uint8_t  _status[1];
	uint8_t  _sync[2];
	uint8_t  _irq[2];
	uint8_t  _bufStatus[2];
	uint8_t  _pktStatus[3];
	uint16_t _irqFlags = 0;
	uint8_t  _rxLen = 0;
	uint32_t _rxTicks = 0;
	uint8_t  _rxBuf[kMaxPayload];

	struct Slot { lora::Event e; uint8_t data[kMaxPayload]; };
	Slot    _ev[kEvents];
	uint8_t _evHead = 0, _evCount = 0;

	volatile bool     _irqPending = false;
	volatile uint32_t _irqTicks = 0;
	iClock* _clock = nullptr;

	sx126x_stats_t _st = {};
};

#include "../src/sx126x.tpp"

#endif /* SX126X_H_ */
