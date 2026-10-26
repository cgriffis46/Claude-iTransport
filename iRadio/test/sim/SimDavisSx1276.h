/*
 * SimDavisSx1276.h
 *
 * An SX1276 (RFM95W) in FSK mode at register level, for davis_sx1276's
 * host tests, on the Davis stations of SimDavis.h (sim::Iss), and the
 * two transports to reach it (a bare ISensorTransport, and itransport's
 * real SPITransport with the HAL calls faked).
 *
 * What it holds a driver to:
 *  - RegOpMode resets to 0x09 (FSK standby, LowFrequencyModeOn set) or,
 *    with startLoRa, 0x81 (left in LoRa standby by rfm95). LongRangeMode
 *    changes only while the chip is asleep. Nothing is received in LoRa
 *    mode, or with LowFrequencyModeOn set (the LF port, on a 915 MHz
 *    board).
 *  - Received only in RX (0x05) on exactly the packet's frequency, with
 *    the Davis settings that matter on the air, from 1 ms after RX was
 *    entered or restarted until the packet ends.
 *  - At the sync word (2.5 ms into the packet) SyncAddressMatch is set,
 *    DIO2 rises if mapped to it, and RegRssiValue and RegAfc take the
 *    packet's values. At the end the FIFO fills, PayloadReady and DIO0
 *    rise, and RegRssiValue drops to the noise floor (-120 dBm): an RSSI
 *    read after PayloadReady is the noise, as on the chip.
 *  - After a packet the receiver takes no other until it is restarted:
 *    by AutoRestartRxMode once the FIFO is read empty, by
 *    RestartRxWithoutPllLock, or by entering RX again.
 *  - Image calibration: ImageCalStart in FSK standby runs for 10 ms
 *    (ImageCalRunning) at the frequency set. A packet received more than
 *    20 MHz from the last calibration (or with none) is counted in
 *    uncalibratedRx: on the chip it would be received with poorer image
 *    rejection, so the tests require none.
 *  - FifoOverrun written as 1 clears the FIFO; RegVersion 0x12.
 *
 * Simplified: the AGC, AFC, preamble detector and RSSI smoothing are not
 * modelled; a packet is either heard whole or not at all. Values from
 * LoRaMac-node, not checked against an SX1276.
 */
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include "ISensorTransport.h"
#include "SPITransport.h"
#include "DavisProtocol.h"
#include "SX1276FskRegs.h"
#include "SimDavis.h"

namespace sim {

using namespace DAVIS;
namespace fsk = sx1276::fsk;

struct Sx1276Fsk {
	uint8_t reg[0x80];
	std::deque<uint8_t> fifo;
	bool payloadReady = false;
	bool syncMatch = false;
	bool present = true;
	bool stuck = false;
	bool refuse = false;
	bool calHangs = false;			// image calibration never finishes
	uint8_t version = fsk::kVersion;
	uint32_t now = 0;
	std::function<void()> dio0;		// PayloadReady rises (if DIO0 is mapped to it)
	std::function<void()> dio2;		// SyncAddress rises (if DIO2 is mapped to it)
	int received = 0, flagReads = 0, writes = 0, lostNotRestarted = 0;
	int uncalibratedRx = 0, imageCals = 0, signalReadsLate = 0;

	static constexpr uint32_t kSettleMs = 1;
	static constexpr uint32_t kImageCalMs = 10;
	static constexpr int kNoiseDbm = -120;
	uint32_t tuneGen = 0;
	uint32_t rxSince = 0;
	bool armed = false;				// in RX and ready for a packet
	bool calRunning = false;
	uint32_t calEnds = 0;
	bool calibrated = false;
	uint32_t calFrf = 0;

	struct Incoming {
		bool on = false;
		uint32_t gen = 0;
		uint8_t raw[kPacketLen];
		int rssi = 0;
		int16_t afc = 0;
	} incoming;

	explicit Sx1276Fsk(bool startLoRa = false) {
		std::memset(reg, 0, sizeof reg);
		reg[fsk::kRegOpMode] = startLoRa ? (uint8_t)(fsk::kOpLoRa | fsk::kOpStandby) : (uint8_t)(fsk::kOpLowFreq | fsk::kOpStandby);
		reg[fsk::kRegSyncValue1] = 0x01;
		reg[fsk::kRegSyncValue1 + 1] = 0x01;
		reg[fsk::kRegRssiThresh] = 0xFF;
		reg[fsk::kRegRssiValue] = (uint8_t)(-kNoiseDbm * 2);
		reg[fsk::kRegRxBw] = 0x15;			// reset: mant 24, exp 5
	}
	uint8_t opMode() const { return reg[fsk::kRegOpMode]; }
	uint8_t mode() const { return (uint8_t)(opMode() & fsk::kOpModeMask); }
	bool isFsk() const { return (opMode() & fsk::kOpLoRa) == 0; }
	bool inRx() const { return mode() == fsk::kOpRx; }
	uint32_t frf() const { return ((uint32_t)reg[6] << 16) | ((uint32_t)reg[7] << 8) | reg[8]; }
	bool davisConfigured() const {
		return isFsk() && (opMode() & fsk::kOpLowFreq) == 0 && (opMode() & 0x60) == 0
			&& reg[fsk::kRegBitrateMsb] == 0x06 && reg[fsk::kRegBitrateMsb + 1] == 0x83
			&& reg[fsk::kRegFdevMsb] == 0x00 && reg[fsk::kRegFdevMsb + 1] == 0xA1
			&& (reg[fsk::kRegRxBw] == fsk::kBw25kHz || reg[fsk::kRegRxBw] == fsk::kBw50kHz)
			&& (reg[fsk::kRegPreambleDetect] & 0x80)
			&& (reg[fsk::kRegSyncConfig] & 0x37) == (fsk::kSyncOn | fsk::kSyncSize2)	// sync on, 2 bytes, 0xAA preamble
			&& reg[fsk::kRegSyncValue1] == 0xCB && reg[fsk::kRegSyncValue1 + 1] == 0x89
			&& (reg[fsk::kRegPacketConfig1] & 0x90) == 0x00								// fixed length, no CRC
			&& (reg[fsk::kRegPacketConfig1 + 1] & 0x40)									// packet mode
			&& reg[fsk::kRegPayloadLength] == kPacketLen;
	}
	bool autoRestart() const { return (reg[fsk::kRegSyncConfig] & 0xC0) != 0; }
	bool dio0Mapped() const { return (reg[fsk::kRegDioMapping1] & 0xC0) == 0x00; }
	bool dio2Mapped() const { return (reg[fsk::kRegDioMapping1] & 0x0C) == 0x0C; }

	void enterRx() { rxSince = now; armed = true; syncMatch = false; }
	void leaveRx() { armed = false; syncMatch = false; }

	void advance() {
		if (calRunning && !calHangs && (int32_t)(now - calEnds) >= 0) {
			calRunning = false;
			calibrated = true;
			calFrf = frf();
			++imageCals;
		}
	}

	void write(uint8_t r, uint8_t v) {
		++writes;
		advance();
		r &= 0x7F;
		switch (r) {
		case fsk::kRegFifo: return;
		case fsk::kRegOpMode: {
			const bool asleep = mode() == fsk::kOpSleep;
			uint8_t nv = v;
			if (!asleep) nv = (uint8_t)((v & ~fsk::kOpLoRa) | (opMode() & fsk::kOpLoRa));	// LongRangeMode kept
			const bool wasRx = inRx();
			const uint8_t old = opMode();
			reg[r] = nv;
			if (nv != old) ++tuneGen;
			if (inRx() && (!wasRx || nv != old)) enterRx();
			else if (!inRx()) leaveRx();
			if (mode() == fsk::kOpSleep) { fifo.clear(); payloadReady = false; }
			return;
		}
		case fsk::kRegRxConfig:
			if ((v & (fsk::kRxRestartNoPllLock | 0x20)) && inRx()) { enterRx(); ++tuneGen; }
			reg[r] = (uint8_t)(v & 0x1F);		// the restart bits are write only
			return;
		case fsk::kRegIrqFlags1: return;
		case fsk::kRegIrqFlags2:
			if (v & fsk::kIrq2FifoOverrun) { fifo.clear(); payloadReady = false; }
			return;
		case fsk::kRegImageCal:
			reg[r] = (uint8_t)(v & ~0x60);
			if ((v & 0x40) && isFsk() && mode() == fsk::kOpStandby) {
				calRunning = true;
				calEnds = now + kImageCalMs;
			}
			return;
		default:
			reg[r] = v;
			if (r >= fsk::kRegFrfMsb && r <= fsk::kRegFrfMsb + 2) ++tuneGen;
			return;
		}
	}
	uint8_t read(uint8_t r) {
		advance();
		r &= 0x7F;
		switch (r) {
		case fsk::kRegFifo: {
			if (fifo.empty()) return 0;
			const uint8_t b = fifo.front();
			fifo.pop_front();
			if (fifo.empty()) {
				payloadReady = false;
				syncMatch = false;
				if (autoRestart() && inRx()) enterRx();
			}
			return b;
		}
		case fsk::kRegVersion: return version;
		case fsk::kRegImageCal: return (uint8_t)(reg[r] | (calRunning ? fsk::kImageCalRunning : 0));
		case fsk::kRegIrqFlags1:
			++flagReads;
			return (uint8_t)(fsk::kIrq1ModeReady | (inRx() ? 0x40 : 0) | (syncMatch ? fsk::kIrq1SyncAddress : 0));
		case fsk::kRegIrqFlags2:
			return (uint8_t)((payloadReady ? fsk::kIrq2PayloadReady : 0) | (fifo.empty() ? 0x40 : 0));
		case fsk::kRegRssiValue:
			if (payloadReady) ++signalReadsLate;
			return reg[r];
		default: return reg[r];
		}
	}

	bool canHear(uint32_t frfAir) const {
		return present && inRx() && armed && frf() == frfAir && davisConfigured()
			&& (int32_t)(now - rxSince) >= (int32_t)kSettleMs;
	}
	void airStart(uint32_t frfAir, const uint8_t raw[kPacketLen], int rssiDbm, int16_t afcSteps) {
		incoming.on = false;
		advance();
		if (!canHear(frfAir)) {
			if (present && inRx() && !armed && frf() == frfAir) ++lostNotRestarted;
			return;
		}
		incoming.on = true;
		incoming.gen = tuneGen;
		std::memcpy(incoming.raw, raw, kPacketLen);
		incoming.rssi = rssiDbm;
		incoming.afc = afcSteps;
	}
	void airSync() {
		if (!incoming.on) return;
		if (!present || !inRx() || incoming.gen != tuneGen) { incoming.on = false; return; }
		syncMatch = true;
		reg[fsk::kRegRssiValue] = (uint8_t)(-incoming.rssi * 2);
		reg[fsk::kRegAfcMsb] = (uint8_t)((uint16_t)incoming.afc >> 8);
		reg[fsk::kRegAfcMsb + 1] = (uint8_t)((uint16_t)incoming.afc & 0xFF);
		if (dio2 && dio2Mapped()) dio2();
	}
	bool airEnd() {
		if (!incoming.on) return false;
		incoming.on = false;
		if (!present || !inRx() || incoming.gen != tuneGen) return false;
		fifo.clear();
		for (uint8_t i = 0; i < kPacketLen; ++i) fifo.push_back(reverseBits(incoming.raw[i]));
		reg[fsk::kRegRssiValue] = (uint8_t)(-kNoiseDbm * 2);		// the packet is over
		payloadReady = true;
		armed = false;									// until restarted
		++received;
		const uint32_t diff = frf() > calFrf ? frf() - calFrf : calFrf - frf();
		if (!calibrated || diff > (uint32_t)(20000000.0 / RFM69_FSTEP_HZ)) ++uncalibratedRx;
		if (dio0 && dio0Mapped()) dio0();
		return true;
	}
};

// ---- transport 1: a bare ISensorTransport ----
class SxBus : public ISensorTransport {
public:
	explicit SxBus(Sx1276Fsk& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse || len == 0 || len > kMaxWriteLen) return false;
		failed = !chip.present;
		if (chip.present) for (uint8_t i = 0; i < len; ++i) chip.write(r == 0 ? 0 : (uint8_t)(r + i), buf[i]);
		busy = true; polls = 1;
		return true;
	}
	bool readRegs(uint8_t r, uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse || len == 0 || len > kMaxWriteLen) return false;
		failed = !chip.present;
		for (uint8_t i = 0; i < len; ++i) buf[i] = chip.present ? chip.read(r == 0 ? 0 : (uint8_t)(r + i)) : 0;
		busy = true; polls = 1;
		return true;
	}
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
private:
	Sx1276Fsk& chip;
	mutable bool busy = false; mutable int polls = 0;
	bool failed = false;
};

// ---- transport 2: itransport's real SPITransport, HAL faked ----
// The SX1276 decodes SPI as the RFM69 does: bit 7 of the first byte set
// is a write, and the address moves on after each byte except the FIFO's.
class SxSpi : public SPITransport {
public:
	explicit SxSpi(Sx1276Fsk& c) : SPITransport(&g_spiBus, nullptr, 0, nullptr), chip(c) {}
	int transfers = 0;
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		if (chip.refuse) return false;
		++transfers;
		exchange(tx, nullptr, n);
		BusTransport::onTransferComplete(&g_spiBus, false);
		return true;
	}
	bool halTransmitReceive(uint8_t* tx, uint8_t* rx, uint16_t n) override {
		if (chip.refuse) return false;
		++transfers;
		exchange(tx, rx, n);
		BusTransport::onTransferComplete(&g_spiBus, false);
		return true;
	}
	void halCsLow() override {}
	void halCsHigh() override {}
private:
	void exchange(const uint8_t* tx, uint8_t* rx, uint16_t n) {
		if (rx) rx[0] = 0;
		if (!chip.present || n == 0) { if (rx) std::memset(rx, 0, n); return; }
		const bool write = tx[0] & 0x80;
		uint8_t r = tx[0] & 0x7F;
		for (uint16_t i = 1; i < n; ++i) {
			if (write) chip.write(r, tx[i]);
			else if (rx) rx[i] = chip.read(r);
			if (r != 0) ++r;
		}
	}
	Sx1276Fsk& chip;
};

} // namespace sim
