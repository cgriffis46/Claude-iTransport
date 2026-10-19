/*
 * SimBxCan.h
 *
 *  An STM32 bxCAN peripheral, simulated at register level for the host
 *  test, under ST's real HAL CAN driver: every register the HAL touches is
 *  a sim::Reg (stand-in stm32l4xx.h), so each write goes through write()
 *  below and gets the hardware's rules. It joins SimCanBus.h's bus as a
 *  CanNode.
 *
 *  The register behaviour is general knowledge of ST's reference manuals
 *  (RM0351 for the L4), not checked against one here:
 *  - MCR: INRQ sets INAK at once (leaving takes 11 recessive bits, taken
 *    as at once unless syncStuck); SLEEP sets SLAK while INRQ is clear;
 *    RESET resets everything (reset values MCR 0x00010002, MSR 0x00000C02,
 *    TSR 0x1C000000, BTR 0x01230000); TXFP, NART, ABOM, RFLM read back.
 *  - MSR: INAK, SLAK read only; ERRI, WKUI, SLAKI write 1 to clear.
 *  - TSR: RQCPx write 1 to clear (and with it TXOKx, ALSTx, TERRx); ABRQx
 *    aborts a pending mailbox (RQCP set, TXOK clear); TMEx, CODE (the
 *    lowest empty mailbox) read only.
 *  - RF0R/RF1R: FMP (0..3) read only; FULL, FOVR write 1 to clear; RFOM
 *    releases the oldest. Three deep; with RFLM 0 an overrun replaces the
 *    newest.
 *  - ESR: TEC, REC, BOFF, EPVF, EWGF read only; LEC writable.
 *  - BTR only in initialisation mode. TIxR.TXRQ requests a transmission.
 *  - ERRI is set when EWGF, EPVF or BOFF rises (or LEC changes) and its
 *    enable bit (EWGIE, EPVIE, BOFIE, LECIE) is set.
 *  - Bus-off at TEC > 255. With ABOM it recovers after 128 x 11 recessive
 *    bits; without, only after software enters and leaves initialisation
 *    mode, and then 128 x 11 bits.
 *  - TXFP 1: mailboxes go in the order requested; 0: lowest identifier,
 *    then lowest mailbox number.
 *  - Error counting as SimMcp2515's (ACK errors not counted once error
 *    passive).
 *
 *  Faults: initStuck (INAK never set), syncStuck (never leaves
 *  initialisation mode).
 */

#ifndef SIM_BXCAN_H_
#define SIM_BXCAN_H_

#include <stdint.h>
#include <string.h>
#include "stm32l4xx.h"
#include "SimCanBus.h"

namespace sim {

class BxCan : public CanNode, public RegHooks {
public:
	explicit BxCan(uint32_t pclkHz) : pclk(pclkHz) {
		uint16_t id = 0;
		auto bind = [&](Reg& r) { r.owner = this; r.id = id++; };
		bind(regs.MCR); bind(regs.MSR); bind(regs.TSR); bind(regs.RF0R); bind(regs.RF1R);
		bind(regs.IER); bind(regs.ESR); bind(regs.BTR);
		for (auto& m : regs.sTxMailBox) { bind(m.TIR); bind(m.TDTR); bind(m.TDLR); bind(m.TDHR); }
		for (auto& m : regs.sFIFOMailBox) { bind(m.RIR); bind(m.RDTR); bind(m.RDLR); bind(m.RDHR); }
		bind(regs.FMR); bind(regs.FM1R); bind(regs.FS1R); bind(regs.FFA1R); bind(regs.FA1R);
		for (auto& f : regs.sFilterRegister) { bind(f.FR1); bind(f.FR2); }
		reset();
	}

	CAN_TypeDef regs;
	uint32_t pclk;
	bool initStuck = false, syncStuck = false;
	uint32_t overruns = 0, resets = 0;
	uint64_t nowUs = 0;

	// ---- what the tests look at ----
	bool initMode() const { return regs.MSR.v & 1u; }
	bool running() const { return !(regs.MSR.v & 3u); }
	bool busOffNow() const { return regs.ESR.v & 4u; }
	uint8_t tec() const { return (uint8_t)(regs.ESR.v >> 16); }
	uint8_t rec() const { return (uint8_t)(regs.ESR.v >> 24); }
	uint8_t fifoCount(int n) const { return fifo[n].count; }

	// An interrupt the HAL would be called for (RX0, TX or SCE line).
	bool irqPending() const {
		const uint32_t ier = regs.IER.v;
		if ((ier & 0x1u) && (regs.TSR.v & 0x00010101u)) return true;          // TMEIE: an RQCP
		if ((ier & 0x2u) && (regs.RF0R.v & 0x3u)) return true;                // FMPIE0
		if ((ier & 0x4u) && (regs.RF0R.v & 0x8u)) return true;                // FFIE0
		if ((ier & 0x8u) && (regs.RF0R.v & 0x10u)) return true;               // FOVIE0
		if ((ier & 0x10u) && (regs.RF1R.v & 0x3u)) return true;               // FMPIE1
		if ((ier & 0x8000u) && (regs.MSR.v & 0x4u)) return true;              // ERRIE: ERRI
		return false;
	}

	// ---- RegHooks ----
	void write(uint16_t id, uint32_t& v, uint32_t x) override {
		switch (id) {
		case 0: writeMcr(x); return;
		case 1: v &= ~(x & 0x1Cu); return;                                       // MSR: ERRI, WKUI, SLAKI w1c
		case 2: writeTsr(x); return;
		case 3: writeRf(0, x); return;
		case 4: writeRf(1, x); return;
		case 5: v = x & 0x00038F7Fu; return;                                     // IER
		case 6: v = (v & ~0x70u) | (x & 0x70u); return;                          // ESR: LEC only
		case 7: if (initMode()) v = x & 0xC37F03FFu; return;                     // BTR: initialisation mode only
		default: break;
		}
		if (id >= 8 && id < 20) {                                                // TX mailboxes
			const int mb = (id - 8) / 4, r = (id - 8) % 4;
			const bool pending = regs.sTxMailBox[mb].TIR.v & 1u;
			if (pending) { ++writesWhilePending; return; }
			v = x;
			if (r == 0 && (x & 1u)) request(mb);
			return;
		}
		if (id >= 20 && id < 28) return;                                         // RX FIFO mailboxes: read only
		v = x;                                                                   // filters
	}
	uint32_t writesWhilePending = 0;

	// ---- CanNode ----
	uint32_t bitrate() const override {
		const uint32_t btr = regs.BTR.v;
		const uint32_t brp = (btr & 0x3FFu) + 1u, ts1 = ((btr >> 16) & 0xFu) + 1u, ts2 = ((btr >> 20) & 0x7u) + 1u;
		return pclk / (brp * (1u + ts1 + ts2));
	}
	bool silent() const { return regs.BTR.v & 0x80000000u; }
	bool lbkm() const { return regs.BTR.v & 0x40000000u; }
	bool onBus() const override { return running() && !busOffNow() && !lbkm(); }
	bool acks() const override { return onBus() && !silent(); }
	bool loopback() const override { return lbkm(); }
	bool pendingTx(TxFrame* f) const override {
		if (!running() || busOffNow() || (silent() && !lbkm())) return false;
		int best = -1;
		for (int mb = 0; mb < 3; ++mb) {
			if (!(regs.sTxMailBox[mb].TIR.v & 1u)) continue;
			if (best < 0) { best = mb; continue; }
			if (regs.MCR.v & 0x4u) { if (seq[mb] < seq[best]) best = mb; }          // TXFP: request order
			else if (prio(mb) < prio(best)) best = mb;                              // identifier
		}
		if (best < 0) return false;
		const uint32_t tir = regs.sTxMailBox[best].TIR.v;
		f->buf = best;
		f->ext = tir & 0x4u;
		f->rtr = tir & 0x2u;
		f->id = f->ext ? tir >> 3 : tir >> 21;
		f->dlc = regs.sTxMailBox[best].TDTR.v & 0xFu;
		const uint32_t lo = regs.sTxMailBox[best].TDLR.v, hi = regs.sTxMailBox[best].TDHR.v;
		for (int i = 0; i < 4; ++i) { f->data[i] = (uint8_t)(lo >> (8 * i)); f->data[4 + i] = (uint8_t)(hi >> (8 * i)); }
		return true;
	}
	void txDone(int mb) override {
		regs.sTxMailBox[mb].TIR.v &= ~1u;
		uint32_t t = regs.TSR.v;
		t &= ~(0xFu << (8 * mb));
		t |= (0x3u << (8 * mb));                   // RQCP, TXOK
		t |= (1u << (26 + mb));                    // TME
		regs.TSR.v = t;
		updateCode();
		if (tec() > 0 && !busOffNow()) setCounters(tec() - 1, rec());
		++txOk;
	}
	void txError(int mb, bool ackError) override {
		regs.TSR.v |= (0x8u << (8 * mb));          // TERR
		setLec(ackError ? 3 : 5);                  // acknowledgment error, bit dominant error
		if (!(ackError && tec() >= 128)) addTec(8);
	}
	void lostArbitration(int mb) override { regs.TSR.v |= (0x4u << (8 * mb)); }
	void rxError() override {
		setLec(1);
		if (rec() < 255) setCounters(tec(), rec() + 1);
	}
	void receive(uint32_t id, bool ext, bool rtr, uint8_t dlc, const uint8_t* data) override {
		if (rec() > 0 && rec() < 128) setCounters(tec(), rec() - 1);
		else if (rec() >= 128) setCounters(tec(), 120);
		const uint32_t word = ext ? (id << 3) | 0x4u | (rtr ? 0x2u : 0) : (id << 21) | (rtr ? 0x2u : 0);
		int bank = -1;
		for (int b = 0; b < 28 && bank < 0; ++b) {
			if (!(regs.FA1R.v & (1u << b)) || !(regs.FS1R.v & (1u << b))) continue;   // active, 32 bit
			const uint32_t r1 = regs.sFilterRegister[b].FR1.v, r2 = regs.sFilterRegister[b].FR2.v;
			const bool list = regs.FM1R.v & (1u << b);
			const bool hit = list ? (word & ~1u) == (r1 & ~1u) || (word & ~1u) == (r2 & ~1u)
			                      : (word & r2 & ~1u) == (r1 & r2 & ~1u);
			if (hit) bank = b;
		}
		if (bank < 0) { ++filtered; return; }
		const int n = (regs.FFA1R.v & (1u << bank)) ? 1 : 0;
		Fifo& q = fifo[n];
		Msg m;
		m.rir = word;
		m.rdtr = (dlc & 0xFu) | ((uint32_t)bank << 8);
		m.rdlr = m.rdhr = 0;
		for (int i = 0; i < 4 && !rtr; ++i) {
			m.rdlr |= (uint32_t)(i < dlc ? data[i] : 0) << (8 * i);
			m.rdhr |= (uint32_t)(4 + i < dlc ? data[4 + i] : 0) << (8 * i);
		}
		if (q.count == 3) {
			++overruns;
			(n ? regs.RF1R.v : regs.RF0R.v) |= 0x10u;                            // FOVR
			if (!(regs.MCR.v & 0x8u)) q.m[2] = m;                                 // RFLM 0: the newest replaces the last
		} else {
			q.m[q.count++] = m;
			if (q.count == 3) (n ? regs.RF1R.v : regs.RF0R.v) |= 0x8u;            // FULL
		}
		showFifo(n);
		++rxOk;
	}
	void tick(uint64_t us) override {
		nowUs = us;
		if (busOffNow() && recovering && bitrate() != 0 &&
		    nowUs - recoverFromUs >= 128ull * 11ull * 1000000ull / bitrate()) {
			recovering = false;
			regs.ESR.v &= ~0x7u;
			setCounters(0, 0);
		}
	}
	uint32_t txOk = 0, rxOk = 0, filtered = 0;

private:
	struct Msg { uint32_t rir, rdtr, rdlr, rdhr; };
	struct Fifo { Msg m[3]; uint8_t count = 0; };
	Fifo fifo[2];
	uint32_t seq[3] = {0, 0, 0};
	uint32_t nextSeq = 1;
	bool recovering = false;
	uint64_t recoverFromUs = 0;
	bool wasInitWhileBusOff = false;

	void reset() {
		regs.MCR.v = 0x00010002u;
		regs.MSR.v = 0x00000C02u;
		regs.TSR.v = 0x1C000000u;
		regs.RF0R.v = 0; regs.RF1R.v = 0; regs.IER.v = 0; regs.ESR.v = 0;
		regs.BTR.v = 0x01230000u;
		for (auto& m : regs.sTxMailBox) { m.TIR.v = 0; m.TDTR.v = 0; m.TDLR.v = 0; m.TDHR.v = 0; }
		fifo[0].count = fifo[1].count = 0;
		showFifo(0); showFifo(1);
		recovering = false;
		wasInitWhileBusOff = false;
		++resets;
	}
	void writeMcr(uint32_t x) {
		if (x & 0x8000u) { reset(); return; }                                    // RESET
		const bool wasInit = initMode();
		regs.MCR.v = x & 0x000100FFu;
		uint32_t msr = regs.MSR.v;
		if (x & 1u) { if (!initStuck) msr |= 1u; }                               // INRQ: INAK
		else if (!syncStuck) msr &= ~1u;                                         // leave initialisation (11 recessive bits)
		if ((x & 2u) && !(x & 1u)) msr |= 2u; else msr &= ~2u;                   // SLEEP: SLAK
		regs.MSR.v = msr;
		if (initMode() && busOffNow()) wasInitWhileBusOff = true;
		if (wasInit && !initMode()) {
			if (busOffNow() && (wasInitWhileBusOff || (regs.MCR.v & 0x40u))) { recovering = true; recoverFromUs = nowUs; }
		}
	}
	void writeTsr(uint32_t x) {
		uint32_t t = regs.TSR.v;
		for (int mb = 0; mb < 3; ++mb) {
			if (x & (1u << (8 * mb))) t &= ~(0xFu << (8 * mb));                    // RQCP w1c, with TXOK ALST TERR
			if ((x & (0x80u << (8 * mb))) && (regs.sTxMailBox[mb].TIR.v & 1u)) {  // ABRQ
				regs.sTxMailBox[mb].TIR.v &= ~1u;
				t &= ~(0xFu << (8 * mb));
				t |= (1u << (8 * mb)) | (1u << (26 + mb));                       // RQCP, TME
			}
		}
		regs.TSR.v = t;
		updateCode();
	}
	void writeRf(int n, uint32_t x) {
		Reg& r = n ? regs.RF1R : regs.RF0R;
		r.v &= ~(x & 0x18u);                                                      // FULL, FOVR w1c
		if ((x & 0x20u) && fifo[n].count > 0) {                                   // RFOM: release the oldest
			Fifo& q = fifo[n];
			for (int i = 1; i < q.count; ++i) q.m[i - 1] = q.m[i];
			--q.count;
			showFifo(n);
		}
	}
	void showFifo(int n) {
		Fifo& q = fifo[n];
		Reg& r = n ? regs.RF1R : regs.RF0R;
		r.v = (r.v & ~3u) | q.count;
		CAN_FIFOMailBox_TypeDef& mb = regs.sFIFOMailBox[n];
		if (q.count) { mb.RIR.v = q.m[0].rir; mb.RDTR.v = q.m[0].rdtr; mb.RDLR.v = q.m[0].rdlr; mb.RDHR.v = q.m[0].rdhr; }
	}
	void request(int mb) {
		uint32_t t = regs.TSR.v;
		t &= ~(1u << (26 + mb));                                                  // TME
		regs.TSR.v = t;
		seq[mb] = nextSeq++;
		updateCode();
	}
	void updateCode() {
		uint32_t code = 0;
		for (int mb = 2; mb >= 0; --mb) if (regs.TSR.v & (1u << (26 + mb))) code = (uint32_t)mb;
		regs.TSR.v = (regs.TSR.v & ~(3u << 24)) | (code << 24);
	}
	uint32_t prio(int mb) const {   // the arbitration field: lower wins
		const uint32_t tir = regs.sTxMailBox[mb].TIR.v;
		return tir & 0x4u ? tir >> 3 : (tir >> 21) << 18;
	}
	void setLec(uint32_t lec) {
		regs.ESR.v = (regs.ESR.v & ~0x70u) | (lec << 4);
		if (regs.IER.v & 0x800u) regs.MSR.v |= 0x4u;                              // LECIE: ERRI
	}
	void addTec(uint32_t n) {
		const uint32_t t = tec() + n;
		if (t > 255) {
			setCounters(255, rec());
			if (!busOffNow()) { regs.ESR.v |= 4u; if (regs.IER.v & 0x400u) regs.MSR.v |= 0x4u; }   // BOFF, BOFIE
		} else {
			setCounters(t, rec());
		}
	}
	void setCounters(uint32_t t, uint32_t r) {
		const uint32_t before = regs.ESR.v;
		uint32_t e = (before & 0x74u) | (t << 16) | (r << 24);
		if (t >= 96 || r >= 96) e |= 1u;                                           // EWGF
		if (t >= 128 || r >= 128) e |= 2u;                                         // EPVF
		regs.ESR.v = e;
		const uint32_t rose = e & ~before;
		if (((rose & 1u) && (regs.IER.v & 0x100u)) || ((rose & 2u) && (regs.IER.v & 0x200u)))
			regs.MSR.v |= 0x4u;                                                   // EWGIE, EPVIE: ERRI
	}
};

} // namespace sim

#endif /* SIM_BXCAN_H_ */
