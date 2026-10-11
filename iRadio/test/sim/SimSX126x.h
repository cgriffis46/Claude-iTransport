/*
 * SimSX126x.h
 *
 * For the iRadio host tests: an SX1262 at command level in LoRa mode, on
 * SimAir.h's air (so it hears, and is heard by, SimSX1276.h's radios),
 * and two transports to reach it through: a bare iBlockTransport, and
 * itransport's real SpiBlockTransport with the HAL faked.
 *
 * The chip is an SPI slave taking one byte at a time between select()
 * and deselect(), as the real one: the opcode, its parameters, and for a
 * read command a status byte and then the data, clocked out as the bytes
 * go in. A write command acts when chip-select rises. Where the values
 * come from: SX126xCmds.h (LoRaMac-node and RadioLib), not the
 * datasheet. The register reset values below are made up, with bits set
 * beside the ones the workarounds change, so a driver that writes
 * instead of read-modify-writing is caught.
 *
 * What it holds a driver to:
 *  - BUSY: high for the first read of the pin after every command, for
 *    milliseconds after a calibration, a reset or a wake, and all the time
 *    asleep. A command sent while BUSY is high is ignored and counted
 *    (busyViolations); a test expects none.
 *  - Sleep: a transfer wakes the chip (BUSY high for 1 ms) and is itself
 *    lost; a cold sleep forgets the configuration.
 *  - The board: with a TCXO (hasTcxo), nothing radiates or listens until
 *    SetDio3AsTcxoCtrl gave it tcxoVoltage, and calibrating without it
 *    leaves XOSC_START_ERR. needsDio2Switch: without SetDio2AsRfSwitchCtrl
 *    the antenna is never connected. SetPaConfig sets the OCP register
 *    back to 140 mA, as the datasheet says (from RadioLib's comments).
 *  - Receiving: the air's rules, and the IQ polarity workaround's bit
 *    (0x0736 bit 2 clear for inverted IQ, set otherwise).
 *  - With a TCXO, leaving STDBY_RC starts it: TX and RX begin
 *    SetDio3AsTcxoCtrl's delay later (BUSY high meanwhile), as the chip
 *    waits for the clock. An application must allow for it (LoRaWAN's
 *    radioWakeMs).
 *  - RX single ends with Timeout after SetLoRaSymbNumTimeout's symbols
 *    with no packet begun, or at SetRx's timer. RX continuous puts each
 *    packet after the last in the buffer, so GetRxBufferStatus's start
 *    must be used.
 */
#pragma once
#include <cstdint>
#include <cstring>
#include <functional>
#include <vector>
#include "iBlockTransport.h"
#include "SpiBlockTransport.h"
#include "sx126x.h"   // SX126xCmds.h and sx126::iPins
#include "LoRaPhy.h"
#include "SimAir.h"

namespace sim {

struct Sx126x : Radio {
	// The board and faults.
	bool present = true;        // answers at all
	bool stuck = false;         // transfers never complete
	bool refuse = false;        // the transport cannot start a transfer
	bool txBroken = false;      // TX never finishes
	bool busyStuck = false;     // BUSY never falls
	bool hasTcxo = true;        // RAK4631: a TCXO on DIO3
	uint8_t tcxoVoltage = 2;    // the one it needs (1.8 V)
	bool needsDio2Switch = true;
	const char* versionString = "SX1261 V2D 2D02";   // what an SX1262 says (RadioLib)
	uint8_t rssiRaw = 102;      // -51 dBm
	uint8_t snrRaw = 40;        // 10 dB
	uint8_t signalRaw = 104;
	int corruptNext = 0;        // the next n packets fail their payload CRC
	int headerErrorNext = 0;    // the next n packets fail their header CRC
	std::function<void()> dio1;

	enum Mode : uint8_t { Sleep, StbyRc, StbyXosc, Fs, Rx, Tx };
	Mode mode = StbyRc;
	bool inReset = false;
	uint32_t busyUntil = 0;     // BUSY high until this ms
	int busyReads = 0;          // and for this many more reads of the pin

	// What was configured.
	uint8_t regs[0x1000];
	uint8_t buf[256];
	uint8_t packetType = 0;
	uint32_t steps = 0;
	uint8_t modSf = 7, modBw = 4, modCr = 1, modLdro = 0;
	uint16_t pktPreamble = 8;
	uint8_t pktHeader = 0, pktLen = 255, pktCrc = 1, pktIq = 0;
	uint8_t symbNum = 0;
	uint16_t irqMask = 0, dio1Mask = 0, irq = 0;
	bool tcxoOn = false; uint8_t tcxoV = 0; uint32_t tcxoDelay = 0;
	bool dio2 = false;
	uint8_t regulator = 0, fallback = 0x20;
	uint8_t txBase = 0, rxBase = 0;
	uint16_t devErrors = 0;
	int8_t power = 0; uint8_t ramp = 0;
	uint8_t paConfig[4] = {0, 0, 0, 0};
	uint8_t calImg[2] = {0, 0};
	uint8_t rxLen = 0, rxStart = 0;

	// What happened.
	int busyViolations = 0, badCommands = 0, calibrations = 0, wakes = 0, resets = 0;
	int commands = 0;
	std::vector<uint8_t> opcodes;

	// The running TX/RX.
	bool txOn = false; uint32_t txEnd = 0;
	bool txPending = false, rxPending = false; uint32_t startAt = 0;   // waiting for the TCXO
	uint32_t rxSince = 0; uint32_t rxTimer = 0; bool rxSingle = false;
	uint8_t rxWrite = 0;

	// The SPI stream.
	bool selected = false, ignoring = false;
	std::vector<uint8_t> mosi;

	Sx126x() { por(); }

	// Power on (or NRESET, or a cold wake): everything back to reset values.
	void por() {
		std::memset(regs, 0, sizeof regs);
		std::memset(buf, 0, sizeof buf);
		const size_t n = std::strlen(versionString);
		std::memcpy(regs + sx126::kRegVersionString, versionString, n < 16 ? n : 16);
		regs[sx126::kRegSyncWord] = 0x14; regs[sx126::kRegSyncWord + 1] = 0x24;
		regs[sx126::kRegIqPolarity] = 0x0D;   // bit 2 set (made up, as below)
		regs[sx126::kRegTxModulation] = 0x85;
		regs[sx126::kRegTxClamp] = 0xC0;
		regs[sx126::kRegOcp] = 0x18;          // 60 mA
		regs[sx126::kRegRxGain] = 0x94;
		mode = StbyRc;
		packetType = 0; steps = 0; modSf = 7; modBw = 4; modCr = 1; modLdro = 0;
		pktPreamble = 8; pktHeader = 0; pktLen = 255; pktCrc = 1; pktIq = 0; symbNum = 0;
		irqMask = dio1Mask = irq = 0;
		tcxoOn = false; tcxoV = 0; tcxoDelay = 0; dio2 = false; regulator = 0; fallback = 0x20;
		txBase = rxBase = 0; power = 0; ramp = 0;
		std::memset(paConfig, 0, sizeof paConfig);
		calImg[0] = calImg[1] = 0;
		devErrors = hasTcxo ? sx126::kErrXoscStart : 0;   // the power-on calibration had no clock
		txOn = false; rxSingle = false; rxWrite = 0; txPending = rxPending = false;
		++gen;
		incoming.on = false;
	}

	// ---- the pins ----
	bool busyLevel() {   // what reading BUSY gives
		if (!present) return false;
		if (busyStuck || inReset || mode == Sleep || (int32_t)(now - busyUntil) < 0) return true;
		if (busyReads > 0) { --busyReads; return true; }
		return false;
	}
	void setReset(bool asserted) {
		if (asserted && !inReset) { inReset = true; ++resets; txOn = false; mode = StbyRc; incoming.on = false; }
		else if (!asserted && inReset) { inReset = false; por(); busyUntil = now + 3; }
	}
	bool dio1Level() const { return (irq & dio1Mask) != 0; }

	// ---- the air ----
	bool working() const { return !hasTcxo || (tcxoOn && tcxoV == tcxoVoltage); }
	bool antenna() const { return !needsDio2Switch || dio2; }
	bool inRx() const override { return present && mode == Rx && !rxPending && working() && antenna(); }
	uint32_t freqHz() const override { return sx126::freqFromPllSteps(steps); }
	uint8_t sf() const override { return modSf; }
	uint8_t bw() const override { return sx126::bwFromCode(modBw); }
	bool ldro() const override { return modLdro != 0; }
	uint16_t syncWord() const override { return (uint16_t)((regs[sx126::kRegSyncWord] << 8) | regs[sx126::kRegSyncWord + 1]); }
	bool rxIqMatches(bool txInverted) const override {
		const bool bit = regs[sx126::kRegIqPolarity] & sx126::kIqPolarityBit;
		return (pktIq != 0) == txInverted && bit == !txInverted;
	}

	uint8_t status() const {
		uint8_t m = sx126::kModeStbyRc;
		if (mode == StbyXosc) m = sx126::kModeStbyXosc;
		else if (mode == Fs) m = sx126::kModeFs;
		else if (mode == Rx) m = sx126::kModeRx;
		else if (mode == Tx) m = sx126::kModeTx;
		return (uint8_t)((m << 4) | (1 << 1));   // command status 1: reserved / ok
	}

	void raise(uint16_t bits) {
		const bool before = dio1Level();
		irq = (uint16_t)(irq | (bits & irqMask));
		if (!before && dio1Level() && dio1) dio1();
	}

	// ---- SPI ----
	void select() {
		selected = true;
		mosi.clear();
		ignoring = false;
		if (!present) { ignoring = true; return; }
		if (mode == Sleep) {   // the falling edge wakes it; this transfer is lost
			++wakes;
			por();
			busyUntil = now + 1;
			ignoring = true;
			return;
		}
		if (busyStuck || inReset || (int32_t)(now - busyUntil) < 0 || busyReads > 0) {
			++busyViolations;
			ignoring = true;
		}
	}
	uint8_t xfer(uint8_t b) {
		const size_t i = mosi.size();
		mosi.push_back(b);
		if (!present) return 0x00;
		if (ignoring) return status();
		const uint8_t op = mosi[0];
		auto data = [&](size_t hdr) -> int { return i >= hdr ? (int)(i - hdr) : -1; };
		int k;
		switch (op) {
		case sx126::kCmdReadRegister:
			k = data(4);
			if (k >= 0) return regs[(((mosi[1] << 8) | mosi[2]) + k) & 0xFFF];
			break;
		case sx126::kCmdReadBuffer:
			k = data(3);
			if (k >= 0) return buf[(uint8_t)(mosi[1] + k)];
			break;
		case sx126::kCmdGetIrqStatus:
			k = data(2);
			if (k == 0) return (uint8_t)(irq >> 8);
			if (k == 1) return (uint8_t)irq;
			break;
		case sx126::kCmdGetRxBufferStatus:
			k = data(2);
			if (k == 0) return rxLen;
			if (k == 1) return rxStart;
			break;
		case sx126::kCmdGetPacketStatus:
			k = data(2);
			if (k == 0) return rssiRaw;
			if (k == 1) return snrRaw;
			if (k == 2) return signalRaw;
			break;
		case sx126::kCmdGetDeviceErrors:
			k = data(2);
			if (k == 0) return (uint8_t)(devErrors >> 8);
			if (k == 1) return (uint8_t)devErrors;
			break;
		default:
			break;
		}
		return status();
	}
	void deselect() {
		selected = false;
		if (!present || ignoring || mosi.empty()) return;
		execute(mosi[0], mosi.data() + 1, mosi.size() - 1);
	}

	// From STDBY_RC with a TCXO, the clock has to start first.
	uint32_t warmUpMs() const {
		if (!hasTcxo || mode != StbyRc) return 0;
		return (tcxoDelay + sx126::kTimerStepsPerMs - 1) / sx126::kTimerStepsPerMs;
	}
	void startTx() {
		txPending = false;
		Sent s;
		for (uint8_t i = 0; i < pktLen; ++i) s.data.push_back(buf[(uint8_t)(txBase + i)]);
		s.freqHz = freqHz(); s.sf = modSf; s.bw = bw(); s.crc = pktCrc != 0; s.invertIq = pktIq != 0;
		s.ldro = modLdro != 0; s.syncWord = syncWord(); s.powerDbm = power; s.preamble = pktPreamble;
		lora::Config c = lora::defaultConfig(s.freqHz);
		c.sf = s.sf; c.bw = (lora::Bw)s.bw; c.crc = s.crc; c.cr = modCr; c.preamble = pktPreamble;
		s.start = now;
		s.end = now + (lora::timeOnAirUs(c, pktLen) + 999) / 1000;
		txOn = true;
		txEnd = s.end;
		sent.push_back(s);
		if (air && antenna()) air->start(*this, s);
	}
	void startRx() {
		rxPending = false;
		rxSince = now;
		if (air) air->catchUp(*this);
	}
	void execute(uint8_t op, const uint8_t* p, size_t n);
	void tick(uint32_t t);
	void deliver(const Sent& pk) override;
};

inline void Sx126x::execute(uint8_t op, const uint8_t* p, size_t n) {
	using namespace sx126;
	++commands;
	opcodes.push_back(op);
	busyReads = 1;   // BUSY rises after chip-select does, for a moment
	auto need = [&](size_t m) { if (n < m) { ++badCommands; return false; } return true; };
	switch (op) {
	case kCmdGetStatus: case kCmdReadRegister: case kCmdReadBuffer: case kCmdGetIrqStatus:
	case kCmdGetRxBufferStatus: case kCmdGetPacketStatus: case kCmdGetDeviceErrors:
		break;   // reads: done as the bytes went
	case kCmdSetStandby:
		if (!need(1)) break;
		mode = p[0] ? StbyXosc : StbyRc;
		txOn = false; txPending = rxPending = false;
		++gen;
		incoming.on = false;
		break;
	case kCmdSetSleep:
		if (!need(1)) break;
		mode = Sleep;
		txOn = false; txPending = rxPending = false;
		++gen;
		incoming.on = false;
		break;
	case kCmdSetPacketType: if (need(1)) packetType = p[0]; break;
	case kCmdSetRfFrequency:
		if (!need(4)) break;
		steps = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
		++gen;
		break;
	case kCmdSetModulationParams:
		if (!need(4)) break;
		modSf = p[0]; modBw = p[1]; modCr = p[2]; modLdro = p[3];
		++gen;
		break;
	case kCmdSetPacketParams:
		if (!need(6)) break;
		pktPreamble = (uint16_t)((p[0] << 8) | p[1]); pktHeader = p[2]; pktLen = p[3]; pktCrc = p[4]; pktIq = p[5];
		++gen;
		break;
	case kCmdSetBufferBaseAddr: if (need(2)) { txBase = p[0]; rxBase = p[1]; } break;
	case kCmdWriteBuffer:
		if (!need(1)) break;
		for (size_t i = 1; i < n; ++i) buf[(uint8_t)(p[0] + i - 1)] = p[i];
		break;
	case kCmdWriteRegister: {
		if (!need(2)) break;
		const uint16_t a = (uint16_t)((p[0] << 8) | p[1]);
		for (size_t i = 2; i < n; ++i) {
			const uint16_t r = (uint16_t)((a + i - 2) & 0xFFF);
			if (r >= kRegVersionString && r < kRegVersionString + 16) continue;   // read only
			regs[r] = p[i];
		}
		if (a <= kRegSyncWord + 1 && a + (n - 2) > kRegSyncWord) ++gen;
		break;
	}
	case kCmdSetDioIrqParams:
		if (!need(8)) break;
		irqMask = (uint16_t)((p[0] << 8) | p[1]);
		dio1Mask = (uint16_t)((p[2] << 8) | p[3]);
		break;
	case kCmdClearIrqStatus:
		if (need(2)) irq = (uint16_t)(irq & ~((p[0] << 8) | p[1]));
		break;
	case kCmdSetDio3AsTcxoCtrl:
		if (!need(4)) break;
		tcxoOn = true; tcxoV = p[0] & 0x07;
		tcxoDelay = ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
		break;
	case kCmdSetDio2AsRfSwitch: if (need(1)) dio2 = p[0] != 0; break;
	case kCmdSetRegulatorMode: if (need(1)) regulator = p[0]; break;
	case kCmdSetFallbackMode: if (need(1)) fallback = p[0]; break;
	case kCmdCalibrate:
		if (!need(1)) break;
		++calibrations;
		if (working()) devErrors = (uint16_t)(devErrors & ~kErrXoscStart);
		else devErrors |= kErrXoscStart;
		busyUntil = now + 4;   // about 3.5 ms
		break;
	case kCmdCalibrateImage:
		if (!need(2)) break;
		calImg[0] = p[0]; calImg[1] = p[1];
		busyUntil = now + 1;
		break;
	case kCmdClearDeviceErrors: devErrors = 0; break;
	case kCmdSetPaConfig:
		if (!need(4)) break;
		std::memcpy(paConfig, p, 4);
		regs[kRegOcp] = 0x38;   // 140 mA: SetPaConfig sets it
		break;
	case kCmdSetTxParams: if (need(2)) { power = (int8_t)p[0]; ramp = p[1]; } break;
	case kCmdSetLoRaSymbTimeout: if (need(1)) symbNum = p[0]; break;
	case kCmdStopTimerOnPreamble: break;
	case kCmdSetTx: {
		if (!need(3)) break;
		if (!working() || packetType != kPacketTypeLoRa) { ++badCommands; break; }   // no clock, or not LoRa
		const uint32_t warm = warmUpMs();
		mode = Tx;
		++gen;
		incoming.on = false;
		if (warm) { txPending = true; startAt = now + warm; busyUntil = startAt; }
		else startTx();
		break;
	}
	case kCmdSetRx: {
		if (!need(3)) break;
		if (!working() || packetType != kPacketTypeLoRa) { ++badCommands; break; }
		const uint32_t warm = warmUpMs();
		mode = Rx;
		++gen;
		incoming.on = false;
		rxTimer = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
		rxSingle = rxTimer != 0xFFFFFF;
		rxWrite = rxBase;
		if (warm) { rxPending = true; startAt = now + warm; busyUntil = startAt; }
		else startRx();
		break;
	}
	default:
		++badCommands;
		break;
	}
}

inline void Sx126x::deliver(const Sent& pk) {
	using namespace sx126;
	if (headerErrorNext > 0) {
		--headerErrorNext;
		raise(kIrqHeaderError);
		if (rxSingle) mode = StbyRc;
		return;
	}
	const uint8_t start = rxSingle ? rxBase : rxWrite;
	uint8_t a = start;
	for (uint8_t b : pk.data) buf[a++] = b;
	rxWrite = a;
	rxStart = start;
	rxLen = (uint8_t)pk.data.size();
	uint16_t bits = kIrqRxDone | kIrqHeaderValid;
	if (pk.crc && corruptNext > 0) { --corruptNext; bits |= kIrqCrcError; }
	++received;
	if (rxSingle) mode = StbyRc;
	raise(bits);
}

inline void Sx126x::tick(uint32_t t) {
	using namespace sx126;
	now = t;
	if (txPending && (int32_t)(t - startAt) >= 0) startTx();
	if (rxPending && (int32_t)(t - startAt) >= 0) startRx();
	if (txOn && (int32_t)(t - txEnd) >= 0 && !txBroken) {
		txOn = false;
		mode = StbyRc;
		raise(kIrqTxDone);
	}
	if (incoming.on && !incoming.header && inRx() && incoming.gen == gen && (int32_t)(t - incoming.headerAt) >= 0) {
		incoming.header = true;
		raise(kIrqPreamble | kIrqHeaderValid);
	}
	if (mode == Rx && !rxPending && rxSingle && !incoming.on) {
		const uint32_t symMs = (uint32_t)(((uint64_t)lora::symbolUs(modSf, (lora::Bw)bw()) * symbNum + 999) / 1000);
		const bool symbolsOut = symbNum != 0 && t - rxSince >= symMs;
		const bool timerOut = rxTimer != 0 && t - rxSince >= rxTimer / kTimerStepsPerMs;
		if (symbolsOut || timerOut) {
			++timeouts;
			mode = StbyRc;
			raise(kIrqTimeout);
		}
	}
}

// ---- transport 1: a bare iBlockTransport ----
class Sx126xBus : public iBlockTransport {
public:
	explicit Sx126xBus(Sx126x& c) : chip(c) {}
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
	int failNext = 0;   // the next n transfers report an error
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
		busy = true; polls = 1;
		return true;
	}
	Sx126x& chip;
	mutable bool busy = false; mutable int polls = 0;
	bool failed = false;
};

// ---- transport 2: itransport's real SpiBlockTransport, HAL faked ----
// Each hal*() call completes at once, from inside itself, as an
// interrupt would; chip-select goes to the chip.
static int g_sx126xSpiBus;
class Sx126xSpi : public SpiBlockTransport {
public:
	explicit Sx126xSpi(Sx126x& c) : SpiBlockTransport(&g_sx126xSpiBus, nullptr, 0, nullptr), chip(c) {}
	int transfers = 0;
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) chip.xfer(tx[i]);
		BusTransport::onTransferComplete(&g_sx126xSpiBus, false);
		return true;
	}
	bool halReceive(uint8_t* rx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) rx[i] = chip.xfer(0x00);
		BusTransport::onTransferComplete(&g_sx126xSpiBus, false);
		return true;
	}
	void halCsLow() override { ++transfers; chip.select(); }
	void halCsHigh() override { chip.deselect(); }
private:
	Sx126x& chip;
};

// The board's pins, for the driver.
struct Sx126xPins : sx126::iPins {
	explicit Sx126xPins(Sx126x& c) : chip(c) {}
	bool wired = true;   // NRESET connected
	std::vector<RfPath> paths;
	bool busy() const override { return chip.busyLevel(); }
	bool canReset() const override { return wired; }
	void reset(bool asserted) override { chip.setReset(asserted); }
	void rfSwitch(RfPath p) override { paths.push_back(p); }
	Sx126x& chip;
};

} // namespace sim
