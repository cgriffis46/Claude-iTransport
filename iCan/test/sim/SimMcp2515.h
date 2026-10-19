/*
 * SimMcp2515.h
 *
 *  MCP2515s on a simulated CAN bus, for the host tests.
 *
 *  Mcp2515 is the chip as an SPI slave, a byte at a time: every
 *  instruction of the datasheet's table 12-1 (READ STATUS and RX STATUS
 *  answered, though the driver uses neither), the register map's access
 *  rules (configuration-only registers, read-only bits, BIT MODIFY only on
 *  the shaded registers, the whole byte elsewhere), RX buffer rollover and
 *  overflow, TXnIF/RXnIF/ERRIF/MERRF, INT, mode changes that wait for
 *  pending transmissions (ABAT aborts them), TEC/REC cleared in
 *  configuration mode, the oscillator start-up after RESET, and bus-off
 *  recovery after 128 x 11 recessive bits. Register reset values from
 *  table 11-2 (CANCTRL as 0x87, register 10-1's).
 *
 *  CanBus joins chips: on every advance() the pending frames are
 *  arbitrated (identifier, then standard before extended, data before
 *  remote; per chip, the buffer with the highest TXP, then the highest
 *  number, section 3.2), a frame takes its unstuffed bit count on the bus,
 *  and is acknowledged if another chip in normal mode at the same bit rate
 *  is there. Errors, simplified: no ACK costs the sender 8 (not once it is
 *  error passive, CAN's exception), a frame disturbed by a chip at another
 *  bit rate or by injected noise costs the sender 8 and each receiver 1.
 *  Each success takes 1 off TEC and REC.
 *
 *  Faults: absent (the bus reads 0xFF), stuck (reads 0x00), powerLoss()
 *  (back to reset values), ignoreCnf (configuration writes don't take),
 *  modeStuck (never leaves configuration mode), noise (the next n frames on
 *  the bus are destroyed).
 *
 *  Transports: McpBus (a bare iBlockTransport) and McpSpi (itransport's
 *  real SpiBlockTransport, its HAL faked).
 */

#ifndef SIM_MCP2515_H_
#define SIM_MCP2515_H_

#include <stdint.h>
#include <string.h>
#include <vector>
#include <algorithm>
#include "iBlockTransport.h"
#include "SpiBlockTransport.h"

namespace sim {

class CanBus;

// The bit rate CNF1..3 give with oscHz, or 0 if they aren't valid.
inline uint32_t bitrateOf(uint8_t cnf1, uint8_t cnf2, uint8_t cnf3, uint32_t oscHz) {
	const uint32_t brp = (cnf1 & 0x3F) + 1u;
	const uint32_t prop = (cnf2 & 0x07) + 1u;
	const uint32_t ps1 = ((cnf2 >> 3) & 0x07) + 1u;
	const uint32_t ps2 = (cnf2 & 0x80) ? (cnf3 & 0x07) + 1u : (ps1 > 2 ? ps1 : 2u);   // BTLMODE 0: max(PS1, IPT)
	const uint32_t n = 1 + prop + ps1 + ps2;
	return (uint32_t)(oscHz / (2ull * brp * n));   // rounded down when it isn't exact
}

class Mcp2515 {
public:
	explicit Mcp2515(uint32_t oscHz) : osc(oscHz) { reset(); }

	// ---- faults ----
	bool absent = false;     // MISO floats high
	bool stuck = false;      // MISO held low
	bool ignoreCnf = false;  // CNF1..3 writes don't take
	bool modeStuck = false;  // never leaves configuration mode
	bool refuse = false;     // the transport refuses to start a transfer

	// ---- what the tests look at ----
	uint8_t reg[128];
	uint32_t resets = 0, spiFrames = 0;
	uint32_t txOk = 0, rxOk = 0;
	uint64_t nowUs = 0;
	CanBus* bus = nullptr;

	void powerLoss() { reset(); }

	uint8_t mode() const { return reg[0x0E] & 0xE0; }
	bool intLow() const { return (reg[0x2C] & reg[0x2B]) != 0; }
	uint32_t bitrate() const { return bitrateOf(reg[0x2A], reg[0x29], reg[0x28], osc); }
	uint8_t tec() const { return reg[0x1C]; }
	uint8_t rec() const { return reg[0x1D]; }
	bool busOff() const { return busOffNow; }

	// ---- SPI ----
	void select() { selected = true; nbytes = 0; instrByte = 0; }
	void deselect() {
		if (!selected) return;
		selected = false;
		if (nbytes == 0) return;
		++spiFrames;
		if (instrByte == 0xC0) { reset(); ++resets; ostUntil = nowUs + 128u * 1000000u / osc + 1; resetAtUs = nowUs; afterReset = true; }
		if ((instrByte & 0xF9) == 0x90 && nbytes > 1) {   // READ RX BUFFER: clear RXnIF at CS high
			reg[0x2C] &= (uint8_t)~((instrByte & 0x04) ? 0x02 : 0x01);
		}
	}
	uint8_t xfer(uint8_t in) {
		if (absent) return 0xFF;
		if (stuck) return 0x00;
		if (!selected) return 0xFF;
		uint8_t out = 0xFF;
		const uint32_t i = nbytes++;
		if (nowUs < ostUntil) { ++earlyAccesses; return 0xFF; }   // in reset still
		if (i == 0) {
			if (afterReset && in != 0xC0) {
				afterReset = false;
				if (nowUs - resetAtUs < resetGapUs) resetGapUs = nowUs - resetAtUs;
			}
			instrByte = in; startInstr(); return 0xFF;
		}
		switch (instrByte) {
		case 0x03:   // READ
			if (i == 1) addr = in & 0x7F;
			else { out = reg[addr]; addr = (addr + 1) & 0x7F; }
			break;
		case 0x02:   // WRITE
			if (i == 1) addr = in & 0x7F;
			else { writeReg(addr, in); addr = (addr + 1) & 0x7F; }
			break;
		case 0x05:   // BIT MODIFY
			if (i == 1) addr = in & 0x7F;
			else if (i == 2) bmMask = in;
			else if (i == 3) bitModify(addr, bmMask, in);
			break;
		case 0xA0:   // READ STATUS
			out = readStatus();
			break;
		case 0xB0:   // RX STATUS (not used by the driver)
			out = 0;
			break;
		default:
			if ((instrByte & 0xF8) == 0x40) {        // LOAD TX BUFFER
				writeReg(addr, in);
				addr = (addr + 1) & 0x7F;
			} else if ((instrByte & 0xF9) == 0x90) { // READ RX BUFFER
				out = reg[addr];
				addr = (addr + 1) & 0x7F;
			}
			break;
		}
		return out;
	}
	uint32_t earlyAccesses = 0;   // SPI before the oscillator start-up ended

	// ---- the CAN side, for CanBus ----
	struct TxFrame { int buf; uint32_t id; bool ext, rtr; uint8_t dlc; uint8_t data[8]; };
	bool onBus() const { return !busOffNow && (mode() == 0x00 || mode() == 0x60); }
	bool canSend() const { return !busOffNow && (mode() == 0x00 || mode() == 0x40); }
	// The buffer this chip would send next: highest TXP, then highest number.
	bool pendingTx(TxFrame* f) const {
		int best = -1, bestP = -1;
		for (int n = 2; n >= 0; --n) {
			const uint8_t ctrl = reg[0x30 + 0x10 * n];
			if (!(ctrl & 0x08)) continue;
			if ((ctrl & 0x03) > bestP) { bestP = ctrl & 0x03; best = n; }
		}
		if (best < 0) return false;
		const uint8_t* b = &reg[0x31 + 0x10 * best];
		f->buf = best;
		f->ext = (b[1] & 0x08) != 0;
		const uint32_t sid = ((uint32_t)b[0] << 3) | (b[1] >> 5);
		f->id = f->ext ? (sid << 18) | ((uint32_t)(b[1] & 3) << 16) | ((uint32_t)b[2] << 8) | b[3] : sid;
		f->rtr = (b[4] & 0x40) != 0;
		f->dlc = b[4] & 0x0F;
		memcpy(f->data, &b[5], 8);
		return true;
	}
	void txDone(int buf) {
		uint8_t& ctrl = reg[0x30 + 0x10 * buf];
		ctrl &= (uint8_t)~(0x08 | 0x10 | 0x20);
		reg[0x2C] |= (uint8_t)(0x04 << buf);
		if (reg[0x1C] > 0 && !busOffNow) --reg[0x1C];
		++txOk;
		checkModeChange();
	}
	void txError(int buf, bool ackError) {
		reg[0x30 + 0x10 * buf] |= 0x10;   // TXERR
		reg[0x2C] |= 0x80;                 // MERRF
		// An error-passive transmitter's ACK error doesn't count (CAN's exception)
		if (!(ackError && reg[0x1C] >= 128)) addTec(8);
	}
	void lostArbitration(int buf) { reg[0x30 + 0x10 * buf] |= 0x20; }
	void rxError() {
		reg[0x2C] |= 0x80;
		if (reg[0x1D] < 255) { ++reg[0x1D]; updateEflg(); }
	}
	// A frame seen on the bus (or looped back).
	void receive(uint32_t id, bool ext, bool rtr, uint8_t dlc, const uint8_t* data) {
		if (reg[0x1D] > 0 && reg[0x1D] < 128) --reg[0x1D];
		else if (reg[0x1D] >= 128) reg[0x1D] = 120;   // passive receiver back under 128 (simplified)
		updateEflg();
		uint8_t b[13];
		if (ext) {
			b[0] = (uint8_t)(id >> 21);
			b[1] = (uint8_t)((((id >> 18) & 7) << 5) | 0x08 | ((id >> 16) & 3));
			b[2] = (uint8_t)(id >> 8);
			b[3] = (uint8_t)id;
			b[4] = (uint8_t)((rtr ? 0x40 : 0) | (dlc & 0x0F));
		} else {
			b[0] = (uint8_t)(id >> 3);
			b[1] = (uint8_t)(((id & 7) << 5) | (rtr ? 0x10 : 0));
			b[2] = 0; b[3] = 0;
			b[4] = (uint8_t)(dlc & 0x0F);
		}
		memset(&b[5], 0, 8);
		if (!rtr) memcpy(&b[5], data, dlc > 8 ? 8 : dlc);
		int to;
		if (!(reg[0x2C] & 0x01)) to = 0;
		else if ((reg[0x60] & 0x04) && !(reg[0x2C] & 0x02)) to = 1;
		else {
			const uint8_t bit = (reg[0x60] & 0x04) ? 0x80 : 0x40;   // RX1OVR with rollover, else RX0OVR
			if (!(reg[0x2D] & bit)) ++overflowEvents;               // the flag goes up (again)
			reg[0x2D] |= bit;
			++overflows;
			return;
		}
		memcpy(&reg[0x61 + 0x10 * to], b, 13);
		reg[0x60 + 0x10 * to] = (uint8_t)((reg[0x60 + 0x10 * to] & 0x67) | (rtr ? 0x08 : 0));
		reg[0x2C] |= (uint8_t)(1u << to);
		++rxOk;
	}
	uint32_t overflows = 0;        // frames lost
	uint32_t overflowEvents = 0;   // times an overflow flag went up
	uint64_t resetGapUs = ~0ull;   // the shortest time from a RESET to the next access

	// Time passes; bus-off recovery after 128 x 11 bit times.
	void tick(uint64_t us) {
		nowUs = us;
		if (busOffNow && bitrate() != 0 && mode() != 0x80 &&
		    nowUs - busOffAtUs >= 128ull * 11ull * 1000000ull / bitrate()) {
			busOffNow = false;
			reg[0x1C] = 0; reg[0x1D] = 0;
			updateEflg();
		}
	}

private:
	void reset() {
		memset(reg, 0, sizeof reg);
		reg[0x0E] = 0x80;   // configuration mode
		reg[0x0F] = 0x87;
		for (int r = 0x00; r < 0x0E; ++r) reg[r] = 0;
		busOffNow = false;
		selected = false;
	}
	void startInstr() {
		if ((instrByte & 0xF8) == 0x40) {   // LOAD TX BUFFER 0100 0abc
			static const uint8_t start[6] = {0x31, 0x36, 0x41, 0x46, 0x51, 0x56};
			addr = start[(instrByte & 0x07) < 6 ? (instrByte & 0x07) : 0];
		} else if ((instrByte & 0xF9) == 0x90) {   // READ RX BUFFER 1001 0nm0
			static const uint8_t start[4] = {0x61, 0x66, 0x71, 0x76};
			addr = start[(instrByte >> 1) & 0x03];
		} else if ((instrByte & 0xF8) == 0x80) {   // RTS 1000 0nnn
			for (int n = 0; n < 3; ++n) if (instrByte & (1 << n)) requestTx(n);
		}
	}
	uint8_t readStatus() const {
		const uint8_t f = reg[0x2C];
		return (uint8_t)((f & 0x03) | ((reg[0x30] & 0x08) >> 1) | ((f & 0x04) << 1) |
		                 ((reg[0x40] & 0x08) << 1) | ((f & 0x08) << 2) | ((reg[0x50] & 0x08) << 3) | ((f & 0x10) << 3));
	}
	void requestTx(int n) {
		if (mode() == 0x80 || mode() == 0x60) return;   // not in configuration or listen-only mode
		reg[0x30 + 0x10 * n] |= 0x08;
	}
	static bool bitModifiable(uint8_t a) {
		return a == 0x0C || a == 0x0D || (a & 0x0F) == 0x0F || (a >= 0x28 && a <= 0x2D) ||
		       a == 0x30 || a == 0x40 || a == 0x50 || a == 0x60 || a == 0x70;
	}
	void bitModify(uint8_t a, uint8_t mask, uint8_t v) {
		if (!bitModifiable(a)) mask = 0xFF;
		writeReg(a, (uint8_t)((reg[a] & ~mask) | (v & mask)), true);
	}
	void writeReg(uint8_t a, uint8_t v, bool viaBitModify = false) {
		(void)viaBitModify;
		const bool config = mode() == 0x80;
		if ((a & 0x0F) == 0x0E) return;                         // CANSTAT: read only
		if ((a & 0x0F) == 0x0F) { writeCanCtrl(v); return; }    // CANCTRL, at every address
		if (a == 0x1C || a == 0x1D) return;                     // TEC, REC
		if (a >= 0x28 && a <= 0x2A) {                            // CNF3..1: configuration mode only
			if (!config || ignoreCnf) return;
			if (a == 0x28) v &= 0xC7;
			reg[a] = v;
			return;
		}
		if (a < 0x20 || (a >= 0x20 && a < 0x28)) {               // filters, masks: configuration mode only
			if (!config && a != 0x0C) return;
			if (a == 0x0D && !config) return;
			reg[a] = v;
			return;
		}
		if (a == 0x2D) { reg[a] = (uint8_t)(reg[a] & ~(~v & 0xC0)); return; }   // EFLG: only RXnOVR can be cleared
		if (a == 0x30 || a == 0x40 || a == 0x50) {               // TXBnCTRL: TXREQ and TXP
			if (v & 0x08) { if (mode() != 0x80 && mode() != 0x60) reg[a] |= 0x08; }
			else reg[a] &= (uint8_t)~0x08;
			reg[a] = (uint8_t)((reg[a] & ~0x03) | (v & 0x03));
			return;
		}
		if (a == 0x60) {                                         // RXB0CTRL: RXM, BUKT (BUKT1 copies it)
			reg[a] = (uint8_t)((reg[a] & 0x09) | (v & 0x64) | ((v & 0x04) ? 0x02 : 0));
			return;
		}
		if (a == 0x70) { reg[a] = (uint8_t)((reg[a] & 0x0F) | (v & 0x60)); return; }
		if ((a >= 0x31 && a <= 0x3D) || (a >= 0x41 && a <= 0x4D) || (a >= 0x51 && a <= 0x5D)) {
			const int n = (a - 0x30) >> 4;
			if (reg[0x30 + 0x10 * n] & 0x08) { ++writesWhilePending; return; }   // TXREQ set: the datasheet says don't
			reg[a] = v;
			return;
		}
		if (a >= 0x61 && a <= 0x6D) return;                      // RX buffers: read only
		if (a >= 0x71 && a <= 0x7D) return;
		reg[a] = v;                                              // CANINTE, CANINTF
	}
public:
	uint32_t writesWhilePending = 0;
private:
	void writeCanCtrl(uint8_t v) {
		reg[0x0F] = v;
		if (v & 0x10) {   // ABAT: pending transmissions abort
			for (int n = 0; n < 3; ++n) {
				uint8_t& c = reg[0x30 + 0x10 * n];
				if (c & 0x08) { c &= (uint8_t)~0x08; c |= 0x40; }
			}
		}
		checkModeChange();
	}
	void checkModeChange() {
		const uint8_t want = reg[0x0F] & 0xE0;
		if (want == mode()) return;
		if (want != 0x00 && want != 0x40 && want != 0x60 && want != 0x80 && want != 0x20) return;
		if (modeStuck && mode() == 0x80) return;
		for (int n = 0; n < 3; ++n) if (reg[0x30 + 0x10 * n] & 0x08) return;   // waits for pending transmissions
		reg[0x0E] = (uint8_t)((reg[0x0E] & 0x1F) | want);
		if (want == 0x80) { reg[0x1C] = 0; reg[0x1D] = 0; busOffNow = false; updateEflg(); }
	}
	void addTec(uint8_t n) {
		const uint32_t t = reg[0x1C] + n;
		if (t > 255) {
			reg[0x1C] = 255;
			if (!busOffNow) { busOffNow = true; busOffAtUs = nowUs; }
		} else {
			reg[0x1C] = (uint8_t)t;
		}
		updateEflg();
	}
	void updateEflg() {
		const uint8_t t = reg[0x1C], r = reg[0x1D];
		uint8_t e = reg[0x2D] & 0xC0;
		if (t >= 96 || r >= 96) e |= 0x01;
		if (r >= 96) e |= 0x02;
		if (t >= 96) e |= 0x04;
		if (r >= 128) e |= 0x08;
		if (t >= 128) e |= 0x10;
		if (busOffNow) e |= 0x20;
		if ((e & 0x3F) != (reg[0x2D] & 0x3F)) reg[0x2C] |= 0x20;   // ERRIF
		reg[0x2D] = e;
	}

	uint32_t osc;
	bool selected = false;
	uint32_t nbytes = 0;
	uint8_t instrByte = 0, addr = 0, bmMask = 0;
	uint64_t ostUntil = 0;
	uint64_t resetAtUs = 0;
	bool afterReset = false;
	bool busOffNow = false;
	uint64_t busOffAtUs = 0;
};

// The bus: chips joined, frames arbitrated and timed.
class CanBus {
public:
	void attach(Mcp2515& c) { chips.push_back(&c); c.bus = this; }
	int noise = 0;              // the next n frames are destroyed
	uint32_t frames = 0, errorFrames = 0;
	// Frames put on the bus by the test itself (another node, not a chip):
	// sent at bitrate with an ACK from whoever is listening.
	struct Raw { uint32_t id; bool ext, rtr; uint8_t dlc; uint8_t data[8]; uint32_t bitrate; };
	std::vector<Raw> rawQueue;

	static uint32_t bits(bool ext, bool rtr, uint8_t dlc) {
		const uint32_t n = rtr ? 0 : (dlc > 8 ? 8 : dlc);
		return (ext ? 67u : 47u) + 8u * n;   // unstuffed, with the 3 bit intermission
	}

	void advance(uint64_t toUs) {
		for (Mcp2515* c : chips) c->tick(toUs);
		while (true) {
			if (busyUntil > toUs) return;
			const uint64_t start = busyUntil > lastUs ? busyUntil : lastUs;
			if (!startFrame(start)) { busyUntil = toUs; break; }
		}
		lastUs = toUs;
	}

private:
	struct Cand { Mcp2515* chip; Mcp2515::TxFrame f; bool raw; size_t rawIdx; uint32_t rate; };

	static bool before(const Cand& a, const Cand& b) {
		// Arbitration: the base identifier, then a standard frame before an
		// extended one with the same base, then the rest, data before remote.
		const uint32_t ab = a.f.ext ? a.f.id >> 18 : a.f.id, bb = b.f.ext ? b.f.id >> 18 : b.f.id;
		if (ab != bb) return ab < bb;
		if (a.f.ext != b.f.ext) return !a.f.ext;
		if (a.f.ext && a.f.id != b.f.id) return a.f.id < b.f.id;
		return !a.f.rtr && b.f.rtr;
	}

	// One frame from start: true if one went (or was destroyed).
	bool startFrame(uint64_t start) {
		std::vector<Cand> cands;
		for (Mcp2515* c : chips) {
			Cand k; k.chip = c; k.raw = false; k.rawIdx = 0; k.rate = c->bitrate();
			if (c->canSend() && c->pendingTx(&k.f)) {
				if (c->mode() == 0x40) {   // loopback: never on the bus
					c->txDone(k.f.buf);
					c->receive(k.f.id, k.f.ext, k.f.rtr, k.f.dlc, k.f.data);
					return true;
				}
				cands.push_back(k);
			}
		}
		if (!rawQueue.empty()) {
			Cand k; k.chip = nullptr; k.raw = true; k.rawIdx = 0; k.rate = rawQueue[0].bitrate;
			k.f.buf = -1; k.f.id = rawQueue[0].id; k.f.ext = rawQueue[0].ext; k.f.rtr = rawQueue[0].rtr;
			k.f.dlc = rawQueue[0].dlc; memcpy(k.f.data, rawQueue[0].data, 8);
			cands.push_back(k);
		}
		if (cands.empty()) return false;
		Cand w = cands[0];
		for (const Cand& c : cands) if (before(c, w)) w = c;
		for (const Cand& c : cands) if (c.chip && c.chip != w.chip) c.chip->lostArbitration(c.f.buf);
		const uint32_t rate = w.rate ? w.rate : 1;
		busyUntil = start + (uint64_t)bits(w.f.ext, w.f.rtr, w.f.dlc) * 1000000ull / rate + 1;
		++frames;

		// Who hears it, who acknowledges, who is at the wrong rate.
		bool ack = false, disturbed = noise > 0;
		if (noise > 0) --noise;
		for (Mcp2515* c : chips) {
			if (c == w.chip || !c->onBus()) continue;
			if (c->bitrate() != w.rate) { if (c->mode() == 0x00) disturbed = true; continue; }
			if (c->mode() == 0x00) ack = true;
		}
		if (w.raw) ack = true;   // the test's node is acknowledged by its own peers
		if (disturbed) {
			++errorFrames;
			if (w.chip) w.chip->txError(w.f.buf, false);
			for (Mcp2515* c : chips) if (c != w.chip && c->onBus() && c->mode() == 0x00) c->rxError();
			if (w.raw) rawQueue.erase(rawQueue.begin());   // the raw node gives up (keeps tests simple)
			return true;
		}
		if (!ack) {
			++errorFrames;
			w.chip->txError(w.f.buf, true);
			return true;
		}
		if (w.chip) w.chip->txDone(w.f.buf);
		else rawQueue.erase(rawQueue.begin());
		for (Mcp2515* c : chips) {
			if (c == w.chip || !c->onBus() || c->bitrate() != w.rate) continue;
			c->receive(w.f.id, w.f.ext, w.f.rtr, w.f.dlc, w.f.data);
		}
		return true;
	}

	std::vector<Mcp2515*> chips;
	uint64_t busyUntil = 0, lastUs = 0;
};

// ---- transport 1: a bare iBlockTransport ----
class McpBus : public iBlockTransport {
public:
	explicit McpBus(Mcp2515& c) : chip(c) {}
	bool beginWrite(const uint8_t* h, uint8_t hl, const uint8_t* d, size_t n) override { return go(h, hl, d, nullptr, n); }
	bool beginRead(const uint8_t* h, uint8_t hl, uint8_t* d, size_t n) override { return go(h, hl, nullptr, d, n); }
	bool isBusy() const override {
		if (!busy) return false;
		if (hang) return true;
		if (polls > 0) { --polls; return true; }
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	int failNext = 0;   // the next n transfers report an error
	bool hang = false;  // transfers never finish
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
	Mcp2515& chip;
	mutable bool busy = false; mutable int polls = 0;
	bool failed = false;
};

// ---- transport 2: itransport's real SpiBlockTransport, HAL faked ----
// Each hal*() call completes at once, from inside itself, as an
// interrupt would; chip-select goes to the chip. Each instance is its own
// SPI bus (its own handle).
class McpSpi : public SpiBlockTransport {
public:
	explicit McpSpi(Mcp2515& c) : SpiBlockTransport(&handle, nullptr, 0, nullptr), chip(c) {}
	int transfers = 0;
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) chip.xfer(tx[i]);
		BusTransport::onTransferComplete(&handle, false);
		return true;
	}
	bool halReceive(uint8_t* rx, uint16_t n) override {
		if (chip.refuse) return false;
		for (uint16_t i = 0; i < n; ++i) rx[i] = chip.xfer(0x00);
		BusTransport::onTransferComplete(&handle, false);
		return true;
	}
	void halCsLow() override { ++transfers; chip.select(); }
	void halCsHigh() override { chip.deselect(); }
private:
	int handle = 0;
	Mcp2515& chip;
};

} // namespace sim

#endif /* SIM_MCP2515_H_ */
