/*
 * SimVl53l0x.h
 *
 * A simulated VL53L0X for the host tests, at register level over I2C: a
 * write is a register number and then data to consecutive registers; a
 * read continues from the register the last write named. Used by
 * vl53l0x_test.cpp and vl53l0x_ref_test.cpp (Pololu's library on the
 * same chip).
 *
 * The chip's register map isn't published; this models what Pololu's
 * library and ST's API do to it, and makes up the rest (marked):
 *  - Pages: 0xFF selects one of eight banks of registers (0..7); 0xFF
 *    itself is in every page.
 *  - 0xBF written 0 holds it in reset: everything reads 0 (0xC0 too, as
 *    ST's ResetDevice() expects); written 1 it boots for bootMs (0xC0
 *    still 0), then its registers are back at their reset values. Most
 *    reset values here are made up; 0xC0 = 0xEE is the model ID.
 *  - The NVM handshake getSpadInfo() uses: 0x83 written 0 in page 7,
 *    then 0x83 reads non-zero after nvmMs (0x10, made up) and 0x92 in
 *    page 7 holds the SPAD count and type (spadInfo).
 *  - The reference SPAD map at 0xB0..0xB5 (page 0) as the NVM leaves it
 *    (refMap).
 *  - SYSRANGE_START (0x00, page 0): 0x01 or 0x41 one measurement (a
 *    calibration in Pololu's init; counted), 0x02 back to back, 0x04
 *    timed (every 0x04..0x07 / 0xF8 ms, or measureMs if longer); 0x00
 *    or 0x01 while ranging stops it. A result fills 0x14..0x1F and sets
 *    0x13 bit 2 (new sample) and calls onInterrupt; 0x0B bit 0 clears
 *    0x13. A result while 0x13 is still set is an overrun.
 *  - The stop variable (0x91, page 1) is 0x3C at reset (made up); a start
 *    with it not as it was at reset is counted (badStop): Pololu writes
 *    it back before every start.
 */
#ifndef SIM_VL53L0X_H_
#define SIM_VL53L0X_H_

#include <stdint.h>
#include <string.h>
#include <functional>
#include <vector>
#include <utility>

struct SimVl53l0x {
	uint8_t bank[8][256];
	uint8_t page = 0;
	uint8_t index = 0;
	uint32_t now = 0;				// the test's clock, ms

	// Faults
	bool present = true;
	bool stuck = false;				// transfers never complete (for the mock transports)
	bool refuse = false;			// the transport cannot start a transfer
	bool neverBoots = false;		// 0xC0 stays 0 after a soft reset
	bool nvmStuck = false;			// 0x83 never answers
	bool neverMeasures = false;		// nothing ever finishes
	uint8_t modelId = 0xEE;

	// The chip (made up)
	uint32_t bootMs = 2, nvmMs = 1, measureMs = 33;
	uint8_t spadInfo = 0x85;		// 5 aperture SPADs
	uint8_t refMap[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F};
	uint16_t osc = 0x00A5;
	uint8_t stopVariable = 0x3C;

	// The scene
	uint16_t rangeMm = 600;
	uint8_t deviceStatus = 11;		// a good range
	uint16_t spadsRaw = 0x0C00, signalRaw = 0x0300, ambientRaw = 0x0020;
	std::function<void()> onInterrupt;

	// What happened
	std::vector<std::pair<int, std::vector<uint8_t>>> writes;	// page << 8 | register, data
	int resets = 0, results = 0, overruns = 0, singleShots = 0, writesWhileRanging = 0, badStop = 0, nacks = 0;
	int readyPolls = 0;			// reads of 0x13 while ranging
	std::vector<uint8_t> startModes;
	std::vector<uint8_t> singleSeq;	// 0x01 at each single measurement (0x01 VHV, 0x02 phase)
	std::vector<uint8_t> singleModes;	// what started it: 0x41 (with VHV) or 0x01
	uint8_t image[8][256];		// the registers when ranging last started

	SimVl53l0x() { memset(image, 0, sizeof image); powerOn(); }

	void powerOn() {
		lastNow_ = now;
		inReset = false; ranging = false; nvmAt = 0; nvmArmed = false; single = false; page = 0;
		resetRegs();
		bootAt = nowUs();
	}
	uint8_t& reg(int p, uint8_t r) { return bank[p][r]; }
	uint16_t word(int p, uint8_t r) const { return (uint16_t)((bank[p][r] << 8) | bank[p][r + 1]); }
	uint16_t imageWord(int p, uint8_t r) const { return (uint16_t)((image[p][r] << 8) | image[p][r + 1]); }
	bool isRanging() const { return ranging; }
	int count(int p, uint8_t r) const { int n = 0; for (auto& w : writes) if (w.first == ((p << 8) | r)) ++n; return n; }

	// ---- I2C ------------------------------------------------------------
	bool i2cWrite(const uint8_t* buf, uint16_t len) {
		tick();
		if (!present) { ++nacks; return false; }
		if (len < 1) return true;
		index = buf[0];
		if (len > 1) writes.push_back({(page << 8) | index, std::vector<uint8_t>(buf + 1, buf + len)});
		for (uint16_t i = 1; i < len; ++i) write(index++, buf[i]);
		return true;
	}
	bool i2cRead(uint8_t* buf, uint16_t len) {
		tick();
		if (!present) { ++nacks; return false; }
		for (uint16_t i = 0; i < len; ++i) buf[i] = read(index++);
		return true;
	}

	void tick() {
		if (single && !neverMeasures && nowUs() >= doneAtUs) {
			single = false;
			measure();
			bank[0][0x00] &= (uint8_t)~0x01;	// the start bit clears itself
		}
		if (!ranging || neverMeasures) return;
		while (nowUs() >= doneAtUs) {
			if (bank[0][0x13] & 0x07) ++overruns;
			measure();
			doneAtUs += periodUs();
		}
	}

private:
	bool inReset = false, ranging = false, single = false, nvmArmed = false;
	uint64_t bootAt = 0, nvmAt = 0, doneAtUs = 0;
	mutable uint32_t lastNow_ = 0; mutable uint64_t us_ = 0;
	uint64_t nowUs() const { us_ += (uint64_t)(uint32_t)(now - lastNow_) * 1000u; lastNow_ = now; return us_; }
	bool booted() const { return !inReset && nowUs() >= bootAt; }

	void resetRegs() {
		memset(bank, 0, sizeof bank);
		bank[0][0xC0] = modelId; bank[0][0xC1] = 0xAA; bank[0][0xC2] = 0x10;
		bank[0][0x01] = 0xFF;			// sequence config (made up)
		bank[0][0x84] = 0x11;			// GPIO mux (made up)
		bank[0][0x60] = 0x00;
		bank[0][0xF8] = (uint8_t)(osc >> 8); bank[0][0xF9] = (uint8_t)osc;
		memcpy(&bank[0][0xB0], refMap, 6);
		bank[1][0x91] = stopVariable;
		ranging = false; single = false;
	}

	uint8_t read(uint8_t r) {
		if (r == 0xFF) return page;
		if (inReset || !booted()) return 0;
		if (page == 7 && r == 0x83) return (nvmArmed && !nvmStuck && nowUs() >= nvmAt) ? 0x10 : bank[7][0x83];
		if (page == 7 && r == 0x92) return spadInfo;
		if (page == 0 && r == 0x13 && ranging) ++readyPolls;
		return bank[page][r];
	}

	void write(uint8_t r, uint8_t v) {
		if (r == 0xFF) { page = (uint8_t)(v & 7); return; }
		if (page == 0 && r == 0xBF) {
			if (v == 0) { ++resets; inReset = true; resetRegs(); }
			else if (inReset) { inReset = false; bootAt = neverBoots ? UINT64_MAX : nowUs() + bootMs * 1000u; resetRegs(); }
			return;
		}
		if (inReset || !booted()) return;
		if (page == 7 && r == 0x83) { nvmArmed = v == 0; nvmAt = nowUs() + nvmMs * 1000u; bank[7][0x83] = v; return; }
		if (page == 0 && r == 0x0B) { if (v & 1) bank[0][0x13] &= (uint8_t)~0x07; return; }
		if (page == 0 && r == 0x00) {
			if (ranging && (v == 0x00 || v == 0x01)) { ranging = false; bank[0][0x00] = v; return; }
			bank[0][0x00] = v;
			if (v == 0x02 || v == 0x04) {
				ranging = true; startModes.push_back(v);
				if (bank[1][0x91] != stopVariable) ++badStop;
				memcpy(image, bank, sizeof bank);
				doneAtUs = nowUs() + periodUs();
			} else if (v & 0x01) {
				++singleShots; single = true; singleSeq.push_back(bank[0][0x01]); singleModes.push_back(v);
				doneAtUs = nowUs() + (v == 0x41 ? 2000u : 1000u);	// calibrations: 2 ms and 1 ms (made up)
			}
			return;
		}
		if (ranging) ++writesWhileRanging;
		if (page == 0 && (r == 0xC0 || r == 0xC1 || r == 0xC2 || r == 0x13)) return;	// read-only here
		bank[page][r] = v;
	}

	uint64_t periodUs() const {
		uint64_t p = (uint64_t)measureMs * 1000u;
		if (bank[0][0x00] == 0x04) {
			const uint32_t im = ((uint32_t)bank[0][0x04] << 24) | ((uint32_t)bank[0][0x05] << 16) | ((uint32_t)bank[0][0x06] << 8) | bank[0][0x07];
			const uint16_t o = word(0, 0xF8);
			const uint64_t imUs = o ? (uint64_t)im * 1000u / o : (uint64_t)im * 1000u;
			if (imUs > p) p = imUs;
		}
		return p < 1000 ? 1000 : p;
	}

	void measure() {
		++results;
		auto put = [this](uint8_t r, uint16_t w) { bank[0][r] = (uint8_t)(w >> 8); bank[0][r + 1] = (uint8_t)w; };
		bank[0][0x14] = (uint8_t)((deviceStatus & 0x0F) << 3);
		put(0x16, spadsRaw);
		put(0x1A, signalRaw);
		put(0x1C, ambientRaw);
		put(0x1E, rangeMm);
		bank[0][0x13] = (uint8_t)((bank[0][0x13] & ~0x07) | 0x04);
		if (onInterrupt) onInterrupt();
	}
};

#endif
