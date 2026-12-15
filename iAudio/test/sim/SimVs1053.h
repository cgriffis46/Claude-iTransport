/*
 * SimVs1053.h
 *
 *  A VS1053b as the driver sees it, byte by byte on its two chip selects,
 *  with DREQ and XRESET, in simulated time (ns): every SPI byte takes
 *  8 / spiHz, the test moves time on for the rest.
 *
 *  Modelled from VLSI's datasheet v1.20:
 *   - SCI (7.4): opcode, address, a word; reads shift the register out
 *     during the word. DREQ falls detectCycles CLKI after an operation
 *     (9.6: 16 to 40) and stays low for the register's time from 9.6's
 *     table (MODE with SM_RESET and CLOCKF in XTALI cycles).
 *   - SDI (7.2, 7.3): a 2048 byte FIFO; DREQ is high while 32 bytes fit.
 *   - The rule (7.4, 9.6): no SCI or SDI operation may *finish* before
 *     DREQ is high again after an SCI operation: counted in `early`.
 *   - Reset (4.6, 10.2): XRESET low stops everything; DREQ rises 22000
 *     XTALI cycles after it is released. Software reset (10.3) likewise.
 *   - CLOCKF (9.6.4): CLKI = XTALI x SC_MULT's factor, 1.0x while the
 *     write is being handled.
 *   - SPI speed (4.5, 7.4.4): SCI reads at CLKI/7, writes at CLKI/4:
 *     faster is counted in `tooFast`.
 *   - Decoding: a stream is recognised from its first bytes (an MPEG
 *     frame header FF Ex/Fx, "OggS", "RIFF") and consumed at its byte
 *     rate; anything else is scanned at scanRate. HDAT0/1 (9.6.9),
 *     AUDATA (9.6.6) and DECODE_TIME follow. SM_CANCEL (10.5.2) clears
 *     after cancelLatency more bytes, discarding the FIFO and the header.
 *   - Extra parameters at X 0x1E02 (version 3) and 0x1E06 (endFillByte),
 *     through WRAMADDR/WRAM (9.6.7, 10.11).
 *   - SDI tests (10.12): with SM_TESTS, the sine test's and the exit's 8
 *     byte sequences.
 *  Made up where the datasheet says nothing: the reset values beyond MODE
 *  and STATUS (0), what a software reset does to CLOCKF (cleared here, so
 *  a driver that doesn't write it again is caught), how fast an idle chip
 *  scans, how many bytes a cancel takes, and dreqGlitch (DREQ high in
 *  reset and for 100 us after it: a chip the driver mustn't trust then).
 */

#ifndef SIM_VS1053_H_
#define SIM_VS1053_H_

#include <stdint.h>
#include <string.h>
#include <deque>
#include <vector>
#include "iBlockTransport.h"
#include "SpiBlockTransport.h"
#include "vs1053.h"

namespace sim {

class Vs1053 {
public:
	Vs1053() { powerOn(); }

	// ---- the world ----
	uint64_t nowNs = 0;
	double   spiHz = 1.25e6;
	uint32_t xtali = 12288000;
	uint32_t detectCycles = 40;      // CLKI cycles before DREQ falls after an SCI operation
	uint32_t scanRate = 200000;      // bytes/s consumed while nothing is recognised
	uint32_t oggByteRate = 16000;    // an Ogg stream's (128 kbit/s)
	uint32_t wavByteRate = 88200;    // 22050 Hz 16 bit stereo
	uint8_t  endFill = 0x00;         // X:0x1E06
	uint32_t cancelLatency = 100;    // bytes consumed after SM_CANCEL before it clears
	bool     cancelNever = false;    // SM_CANCEL never clears

	// ---- faults ----
	bool absent = false;         // no chip: SO floats (absentRead), DREQ as absentDreq
	uint8_t absentRead = 0xFF;
	bool absentDreq = false;
	bool dreqStuckLow = false;   // DREQ never rises
	bool stall = false;          // the decoder stops taking bytes (DREQ low once the FIFO fills)
	uint16_t statusValue = 0;    // non-zero: what SCI_STATUS reads
	bool dreqGlitch = false;     // DREQ high in reset and for 100 us after XRESET is released (made up: 10.2 doesn't say)
	bool clockfIgnored = false;  // CLOCKF writes don't take

	// ---- what the tests look at ----
	uint16_t reg[16];
	std::vector<uint8_t> sdiIn;      // every SDI byte the FIFO took, in order
	std::vector<size_t> fileEnds;    // sdiIn's length at each cancel clearing
	uint32_t early = 0;              // operations finished with DREQ still low from an SCI one
	uint32_t sciWhileLow = 0;        // SCI operations started with DREQ low
	uint32_t overflows = 0;          // SDI bytes that didn't fit
	uint32_t tooFast = 0;
	uint32_t badSci = 0;             // SCI frames not 4 bytes, unknown opcodes
	uint32_t modeErrors = 0;         // SM_SDINEW cleared or SM_SDISHARE set
	uint32_t bothSelected = 0;
	uint32_t longSdi = 0;            // SDI bursts (one XDCS selection) over 32 bytes
	uint32_t beforeBoot = 0;         // SCI operations before DREQ rose after a reset
	uint32_t hardResets = 0, softResets = 0, cancels = 0;
	uint32_t sciWrites[16] = {0}, sciReads[16] = {0};
	bool     sineOn = false;
	uint8_t  sineN = 0;
	uint32_t sineStarts = 0, testExits = 0;
	uint64_t consumed = 0;           // bytes the decoder has taken this file

	// ---- pins ----
	bool dreq() const {
		if (absent) return absentDreq;
		if (dreqGlitch && (inReset || nowNs < releasedAt + 100000)) return true;
		if (dreqStuckLow || inReset) return false;
		if (nowNs < bootUntil) return false;
		if (nowNs >= busyFrom && nowNs < busyUntil) return false;
		return fifo.size() + 32 <= kFifo;
	}
	void setReset(bool low) {
		if (low && !inReset) { inReset = true; ++hardResets; }
		else if (!low && inReset) { inReset = false; powerOn(); releasedAt = nowNs; bootUntil = nowNs + xtaliNs(22000); }
	}

	// ---- time ----
	void advanceNs(uint64_t ns) {
		const uint64_t end = nowNs + ns;
		while (nowNs < end) {
			const uint64_t step = (end - nowNs) > 50000 ? 50000 : (end - nowNs);   // 50 us at a time
			nowNs += step;
			decode(step);
		}
	}
	void advanceUs(uint64_t us) { advanceNs(us * 1000u); }

	// ---- SPI, byte by byte ----
	void selectSci() {
		if (sdiSel) ++bothSelected;
		sciSel = true;
		sciLen = 0;
		if (!absent && (inReset || nowNs < bootUntil)) ++beforeBoot;
		else if (!absent && !dreq()) ++sciWhileLow;
	}
	uint8_t xferSci(uint8_t b) {
		byteTime();
		if (absent) return absentRead;
		uint8_t out = 0;
		if (sciLen == 0) sciOp = b;
		else if (sciLen == 1) {
			sciAddr = b & 0x0F;
			if (sciOp == vs10xx::kSciRead) {
				sciOut = readReg(sciAddr);
				if (spiHz > clki() / 7.0) ++tooFast;
			} else if (spiHz > clki() / 4.0) ++tooFast;
		} else if (sciLen == 2) {
			if (sciOp == vs10xx::kSciRead) out = (uint8_t)(sciOut >> 8);
			sciWord = (uint16_t)(b << 8);
		} else if (sciLen == 3) {
			if (sciOp == vs10xx::kSciRead) out = (uint8_t)sciOut;
			sciWord |= b;
		}
		++sciLen;
		return out;
	}
	void deselectSci() {
		sciSel = false;
		if (absent) return;
		if (sciLen != 4 || (sciOp != vs10xx::kSciRead && sciOp != vs10xx::kSciWrite)) { ++badSci; return; }
		checkEarly();
		if (sciOp == vs10xx::kSciWrite) writeReg(sciAddr, sciWord);
		else ++sciReads[sciAddr];
	}
	void selectSdi() {
		if (sciSel) ++bothSelected;
		sdiSel = true;
		sdiBurst = 0;
	}
	void xferSdi(uint8_t b) {
		byteTime();
		if (absent) return;
		if (spiHz > clki() / 4.0) ++tooFast;
		if (++sdiBurst == 33) ++longSdi;   // 7.2: 32 bytes a DREQ check
		checkEarly();
		if (fifo.size() >= kFifo) { ++overflows; return; }
		fifo.push_back(b);
		sdiIn.push_back(b);
	}
	void deselectSdi() { sdiSel = false; }

	double clki() const {
		static const double kMult[8] = {1.0, 2.0, 2.5, 3.0, 3.5, 4.0, 4.5, 5.0};
		if (nowNs < clockfUntil) return xtali;
		return xtali * kMult[reg[vs10xx::SCI_CLOCKF] >> 13];
	}
	vs10xx::Format format() const { return fmt; }

private:
	static constexpr size_t kFifo = 2048;

	uint64_t xtaliNs(uint32_t cycles) const { return (uint64_t)cycles * 1000000000ull / xtali; }
	uint64_t clkiNs(uint32_t cycles) const { return (uint64_t)((double)cycles * 1e9 / clki()); }
	void byteTime() { advanceNs((uint64_t)(8e9 / spiHz)); }

	void powerOn() {
		memset(reg, 0, sizeof(reg));
		reg[vs10xx::SCI_MODE] = vs10xx::kModeAfterBoot;
		reg[vs10xx::SCI_STATUS] = 0x0040;   // version 4, analog drivers on (9.6 footnote 3)
		fifo.clear();
		fmt = vs10xx::Format::None;
		head.clear();
		consumed = 0;
		credit = 0;
		sineOn = false;
		busyFrom = busyUntil = 0;
		clockfUntil = 0;
		wramAddr = 0;
	}

	void checkEarly() {
		if (nowNs >= busyFrom && nowNs < busyUntil) ++early;
	}

	void busy(uint64_t ns) {
		busyFrom = nowNs + clkiNs(detectCycles);
		busyUntil = busyFrom + ns;
	}

	uint16_t readReg(uint8_t a) {
		if (a == vs10xx::SCI_STATUS && statusValue != 0) return statusValue;
		if (a == vs10xx::SCI_WRAM) return readWram();
		return reg[a];
	}

	uint16_t readWram() {
		const uint16_t a = wramAddr++;
		if (a == vs10xx::kParamVersion) return 3;
		if (a == vs10xx::kParamEndFillByte) return endFill;
		if (a == vs10xx::kParamByteRate) return (uint16_t)byteRate();
		return 0;
	}

	void writeReg(uint8_t a, uint16_t v) {
		++sciWrites[a];
		uint64_t t = clkiNs(80);
		switch (a) {
		case vs10xx::SCI_MODE:
			if (!(v & vs10xx::SM_SDINEW) || (v & vs10xx::SM_SDISHARE)) ++modeErrors;
			if (v & vs10xx::SM_RESET) {
				// 10.3: 22000 XTALI cycles; VOL survives (9.6.11), the rest here doesn't.
				++softResets;
				const uint16_t vol = reg[vs10xx::SCI_VOL];
				powerOn();
				reg[vs10xx::SCI_VOL] = vol;
				reg[vs10xx::SCI_MODE] = (uint16_t)(v & ~vs10xx::SM_RESET);
				busy(xtaliNs(22000));
				return;
			}
			if ((v & vs10xx::SM_CANCEL) && !(reg[a] & vs10xx::SM_CANCEL)) cancelFrom = consumed;
			reg[a] = v;
			break;
		case vs10xx::SCI_CLOCKF:
			if (!clockfIgnored) reg[a] = v;
			t = xtaliNs(1200);
			clockfUntil = nowNs + t;
			break;
		case vs10xx::SCI_WRAMADDR: wramAddr = v; t = clkiNs(100); break;
		case vs10xx::SCI_WRAM: ++wramAddr; t = clkiNs(100); break;
		case vs10xx::SCI_DECODE_TIME: reg[a] = v; decodeBase = consumed; t = clkiNs(100); break;
		case vs10xx::SCI_AUDATA: reg[a] = v; t = clkiNs(450); break;
		case vs10xx::SCI_AIADDR: reg[a] = v; t = clkiNs(210); break;
		case vs10xx::SCI_HDAT0: case vs10xx::SCI_HDAT1: break;   // read only
		default: reg[a] = v; break;
		}
		busy(t);
	}

	uint32_t byteRate() const {
		switch (fmt) {
		case vs10xx::Format::Mp3: case vs10xx::Format::Mp2: case vs10xx::Format::Mp1: return mpegRate;
		case vs10xx::Format::Ogg: return oggByteRate;
		case vs10xx::Format::Wav: return wavByteRate;
		default: return scanRate;
		}
	}

	void recognise() {
		if (head.size() < 4) return;
		if (head[0] == 0xFF && (head[1] & 0xE0) == 0xE0) {
			uint16_t kbps = 0;
			uint32_t fs = 0;
			const uint16_t h1 = (uint16_t)((head[0] << 8) | head[1]);
			const uint16_t h0 = (uint16_t)((head[2] << 8) | head[3]);
			vs10xx::decodeHeader(h0, h1, &fmt, &kbps, &fs);
			mpegRate = kbps * 125u;
			reg[vs10xx::SCI_HDAT1] = h1;
			reg[vs10xx::SCI_HDAT0] = h0;
			reg[vs10xx::SCI_AUDATA] = (uint16_t)((fs & 0xFFFE) | (((h0 >> 6) & 3) == 3 ? 0 : 1));
		} else if (memcmp(head.data(), "OggS", 4) == 0) {
			fmt = vs10xx::Format::Ogg;
			reg[vs10xx::SCI_HDAT1] = vs10xx::HDAT1_OGG;
			reg[vs10xx::SCI_HDAT0] = (uint16_t)oggByteRate;
			reg[vs10xx::SCI_AUDATA] = 0xAC45;   // 44100 stereo
		} else if (memcmp(head.data(), "RIFF", 4) == 0) {
			fmt = vs10xx::Format::Wav;
			reg[vs10xx::SCI_HDAT1] = vs10xx::HDAT1_WAV;
			reg[vs10xx::SCI_HDAT0] = (uint16_t)wavByteRate;
			reg[vs10xx::SCI_AUDATA] = 0x5623;   // 22050 stereo
		}
	}

	void testBytes(uint8_t b) {
		head.push_back(b);
		if (head.size() < 8) return;
		const bool zeros = head[4] == 0 && head[5] == 0 && head[6] == 0 && head[7] == 0;
		if (zeros && head[0] == 0x53 && head[1] == 0xEF && head[2] == 0x6E) {
			sineOn = true; sineN = head[3]; ++sineStarts;
		} else if (zeros && memcmp(head.data(), vs10xx::kTestExit, 4) == 0) {
			sineOn = false; ++testExits;
		}
		head.erase(head.begin());
	}

	void decode(uint64_t ns) {
		if (inReset || absent || nowNs < bootUntil) return;
		if (stall && !(reg[vs10xx::SCI_MODE] & vs10xx::SM_CANCEL)) return;
		credit += (double)ns * 1e-9 * (sineOn ? scanRate : byteRate());
		while (credit >= 1.0 && !fifo.empty()) {
			credit -= 1.0;
			const uint8_t b = fifo.front();
			fifo.pop_front();
			++consumed;
			if (reg[vs10xx::SCI_MODE] & vs10xx::SM_TESTS) {
				testBytes(b);
			} else if (fmt == vs10xx::Format::None) {
				head.push_back(b);
				recognise();
				if (fmt == vs10xx::Format::None && head.size() >= 4) head.erase(head.begin());
				if (fmt != vs10xx::Format::None) { head.clear(); decodeBase = consumed - 4; }
			}
			if ((reg[vs10xx::SCI_MODE] & vs10xx::SM_CANCEL) && !cancelNever && consumed - cancelFrom >= cancelLatency) {
				// 9.6.1: decoding stops, the buffer is discarded, SM_CANCEL and HDAT cleared.
				reg[vs10xx::SCI_MODE] = (uint16_t)(reg[vs10xx::SCI_MODE] & ~vs10xx::SM_CANCEL);
				reg[vs10xx::SCI_HDAT0] = reg[vs10xx::SCI_HDAT1] = 0;
				fifo.clear();
				fmt = vs10xx::Format::None;
				head.clear();
				fileEnds.push_back(sdiIn.size());
				++cancels;
				consumed = 0;
				decodeBase = 0;
				credit = 0;
				break;
			}
		}
		if (fifo.empty()) credit = 0;
		if (fmt != vs10xx::Format::None && byteRate() != 0)
			reg[vs10xx::SCI_DECODE_TIME] = (uint16_t)((consumed - decodeBase) / byteRate());
	}

	bool inReset = false;
	uint32_t sdiBurst = 0;
	uint64_t releasedAt = 0;
	uint64_t bootUntil = 0, busyFrom = 0, busyUntil = 0, clockfUntil = 0;
	std::deque<uint8_t> fifo;
	std::vector<uint8_t> head;
	vs10xx::Format fmt = vs10xx::Format::None;
	uint32_t mpegRate = 0;
	double credit = 0;
	uint64_t cancelFrom = 0, decodeBase = 0;
	uint16_t wramAddr = 0;
	bool sciSel = false, sdiSel = false;
	uint8_t sciLen = 0, sciOp = 0, sciAddr = 0;
	uint16_t sciWord = 0, sciOut = 0;
};

// ---- the pins ----
class Vs1053Pins : public vs10xx::iPins {
public:
	explicit Vs1053Pins(Vs1053& c, bool wired = true) : chip(c), resetWired(wired) {}
	bool dreq() const override { ++reads; chip.advanceNs(100); return chip.dreq(); }   // a GPIO read
	bool canReset() const override { return resetWired; }
	void reset(bool asserted) override { chip.setReset(asserted); }
	mutable uint32_t reads = 0;
private:
	Vs1053& chip;
	bool resetWired;
};

// ---- transport 1: a bare iBlockTransport per chip select ----
class VsBus : public iBlockTransport {
public:
	VsBus(Vs1053& c, bool data) : chip(c), sdi(data) {}
	bool refuse = false;        // every transfer refused
	uint32_t refuseNext = 0;    // the next n refused
	bool failAll = false;       // every transfer lands failed
	bool hang = false;          // transfers never land
	uint32_t transfers = 0;

	bool beginWrite(const uint8_t* header, uint8_t headerLen, const uint8_t* data, size_t len) override {
		if (!take()) return false;
		select();
		for (uint8_t i = 0; i < headerLen; ++i) put(header[i]);
		for (size_t i = 0; i < len; ++i) put(data[i]);
		deselect();
		return true;
	}
	bool beginRead(const uint8_t* header, uint8_t headerLen, uint8_t* data, size_t len) override {
		if (!take()) return false;
		select();
		for (uint8_t i = 0; i < headerLen; ++i) put(header[i]);
		for (size_t i = 0; i < len; ++i) data[i] = sdi ? 0xFF : chip.xferSci(0x00);
		deselect();
		return true;
	}
	bool isBusy() const override { return hang; }
	bool lastOpFailed() const override { return failAll; }

private:
	bool take() {
		if (refuse) return false;
		if (refuseNext > 0) { --refuseNext; return false; }
		++transfers;
		return true;
	}
	void select() { if (sdi) chip.selectSdi(); else chip.selectSci(); }
	void deselect() { if (sdi) chip.deselectSdi(); else chip.deselectSci(); }
	void put(uint8_t b) { if (sdi) chip.xferSdi(b); else chip.xferSci(b); }
	Vs1053& chip;
	bool sdi;
};

// ---- transport 2: itransport's real SpiBlockTransport, HAL faked ----
// Two of these on one handle are one SPI bus with two chip selects, as on
// the board: BusTransport finds them the same bus slot.
class VsSpi : public SpiBlockTransport {
public:
	VsSpi(Vs1053& c, bool data, void* handle) : SpiBlockTransport(handle, nullptr, 0, nullptr), chip(c), sdi(data), h(handle) {}
	uint32_t transfers = 0;
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		for (uint16_t i = 0; i < n; ++i) { if (sdi) chip.xferSdi(tx[i]); else chip.xferSci(tx[i]); }
		BusTransport::onTransferComplete(h, false);
		return true;
	}
	bool halReceive(uint8_t* rx, uint16_t n) override {
		for (uint16_t i = 0; i < n; ++i) rx[i] = sdi ? 0xFF : chip.xferSci(0x00);
		BusTransport::onTransferComplete(h, false);
		return true;
	}
	void halCsLow() override { ++transfers; if (sdi) chip.selectSdi(); else chip.selectSci(); }
	void halCsHigh() override { if (sdi) chip.deselectSdi(); else chip.deselectSci(); }
private:
	Vs1053& chip;
	bool sdi;
	void* h;
};

} // namespace sim

#endif /* SIM_VS1053_H_ */
