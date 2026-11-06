/*
 * SimVl53l1x.h
 *
 * A simulated VL53L1X or VL53L4CD for the host tests, at register level
 * over I2C: a write is a 16-bit index (big-endian) and then data to
 * consecutive registers; a read continues from the index the last write
 * left. Used by vl53l1x_test.cpp and vl53l1x_ref_test.cpp (ST's own
 * ULD on the same chip).
 *
 * What it does, as ST's ULDs and Pololu's library expect of the chip
 * (general knowledge where they don't pin it down, and made up where
 * nothing does: the oscillator, PLL and optical centre values, the boot
 * time, NACKs while booting, and register values at reset other than
 * those the default configuration writes):
 *  - 0x0000 written 0 holds the firmware in reset (registers back to
 *    their reset values); written 1 it boots for bootMs, NACKing if
 *    nackWhileBooting; 0x00E5 reads 3 once booted.
 *  - The model ID at 0x010F, the oscillator at 0x0006, the PLL at 0x00DE,
 *    the optical centre at 0x013E, a factory offset at 0x001E.
 *  - 0x0087 = 0x40 (timed: a result every inter-measurement period,
 *    decoded from 0x006C, 0x00DE and ST's factor, or every budgetMs if
 *    longer), 0x21 (back to back, every budgetMs) or 0x10 (one shot);
 *    0 stops. A result fills 0x0089..0x0099 and asserts GPIO1: 0x0031 bit
 *    0 at the active level, which 0x0030 bit 4 sets (set: active low).
 *    0x0086 bit 0 clears it. A result while it is still asserted is
 *    counted (overruns) and overwrites the last.
 *  - The distance reported is the target's plus the offset in 0x001E
 *    (13 bits, 2 fractional, as ST's GetOffset() reads it).
 */
#ifndef SIM_VL53L1X_H_
#define SIM_VL53L1X_H_

#include <stdint.h>
#include <string.h>
#include <functional>
#include <vector>
#include <utility>

struct SimVl53l1x {
	enum Model { L1X, L4CD };
	Model model;
	uint8_t reg[0x200];
	uint16_t index = 0;
	uint32_t now = 0;				// the test's clock, ms

	// Faults
	bool present = true;
	bool stuck = false;				// transfers never complete (for the mock transports)
	bool refuse = false;			// the transport cannot start a transfer
	bool neverBoots = false;
	bool nackWhileBooting = true;
	bool neverReady = false;		// ranging never produces a result
	uint16_t modelId = 0;			// 0: the model's own

	// The chip
	uint32_t bootMs = 2;
	uint32_t budgetMs = 0;			// how long a measurement takes (0: as fast as the period)
	uint16_t oscFreq = 0x0BEB, pll = 0x01AD;
	uint8_t opticalCentre = 0xC7;
	uint16_t nvmOffset = 0x0010;	// +4 mm, from "the factory"

	// The scene
	uint16_t targetMm = 500;
	uint8_t rawStatus = 9;			// 9 is ST's 0, valid
	uint8_t spadCount = 12;
	uint16_t signalRaw = 0x0200, ambientRaw = 0x0010, sigmaRaw = 0x0014, signalCorrRaw = 0x01F0;
	std::function<void()> onInterrupt;	// GPIO1 asserted (the test calls the driver's onInt())

	// What happened
	std::vector<std::pair<uint16_t, std::vector<uint8_t>>> writes;	// index, data
	int softResets = 0, results = 0, overruns = 0, writesWhileRanging = 0, nacks = 0;
	int readyPolls = 0;			// reads of 0x0031
	std::vector<uint8_t> startModes;	// every 0x0087 start
	std::vector<uint32_t> resultAt;		// when each result was made (ms)
	uint8_t image[0x200];		// the registers when ranging last started

	explicit SimVl53l1x(Model m = L1X) : model(m) { memset(image, 0, sizeof image); powerOn(); }

	void powerOn() {
		lastNow_ = now;
		inReset = false; ranging = false; asserted = false;
		resetRegs();
		bootAt = nowUs();
	}
	uint16_t word(uint16_t r) const { return (uint16_t)((reg[r] << 8) | reg[r + 1]); }
	uint32_t dword(uint16_t r) const { return ((uint32_t)word(r) << 16) | word(r + 2); }
	uint16_t imageWord(uint16_t r) const { return (uint16_t)((image[r] << 8) | image[r + 1]); }
	bool isRanging() const { return ranging; }
	// Writes that start at r (one register, or a run from it)
	int count(uint16_t r) const { int n = 0; for (auto& w : writes) if (w.first == r) ++n; return n; }

	// ---- I2C ------------------------------------------------------------
	bool i2cWrite(const uint8_t* buf, uint16_t len) {
		tick();
		if (!answers()) return false;
		if (len < 2) return true;
		index = (uint16_t)((buf[0] << 8) | buf[1]);
		if (len > 2) writes.push_back({index, std::vector<uint8_t>(buf + 2, buf + len)});
		for (uint16_t i = 2; i < len; ++i) write(index++, buf[i]);
		return true;
	}
	bool i2cRead(uint8_t* buf, uint16_t len) {
		tick();
		if (!answers()) return false;
		reg[0x00E5] = booted() ? 0x03 : 0x00;
		for (uint16_t i = 0; i < len; ++i) {
			if (index == 0x0031) ++readyPolls;
			buf[i] = index < sizeof reg ? reg[index] : 0;
			++index;
		}
		return true;
	}

	void tick() {
		if (!ranging || neverReady) return;
		while (nowUs() >= nextAtUs) {
			if (asserted) ++overruns;
			measure();
			nextAtUs += periodUs();
			if (mode == 0x10) { ranging = false; break; }
		}
	}

private:
	bool inReset = false, ranging = false, asserted = false;
	uint8_t mode = 0;
	uint64_t bootAt = 0, nextAtUs = 0;
	mutable uint32_t lastNow_ = 0; mutable uint64_t us_ = 0;
	uint64_t nowUs() const { us_ += (uint64_t)(uint32_t)(now - lastNow_) * 1000u; lastNow_ = now; return us_; }

	bool booted() const { return !inReset && !neverBoots && nowUs() >= bootAt; }
	bool answers() {
		if (!present) { ++nacks; return false; }
		if (!inReset && !booted() && nackWhileBooting) { ++nacks; return false; }
		return true;
	}

	void resetRegs() {
		memset(reg, 0, sizeof reg);
		const uint16_t id = modelId ? modelId : (model == L1X ? 0xEACC : 0xEBAA);
		reg[0x010F] = (uint8_t)(id >> 8); reg[0x0110] = (uint8_t)id;
		reg[0x0006] = (uint8_t)(oscFreq >> 8); reg[0x0007] = (uint8_t)oscFreq;
		reg[0x00DE] = (uint8_t)(pll >> 8); reg[0x00DF] = (uint8_t)pll;
		reg[0x013E] = opticalCentre;
		reg[0x001E] = (uint8_t)(nvmOffset >> 8); reg[0x001F] = (uint8_t)nvmOffset;
		reg[0x0030] = 0x01;		// active high (made up; ST's configuration sets it)
		ranging = false; asserted = false;
		updateGpio();
	}
	void updateGpio() {
		const uint8_t active = (reg[0x0030] & 0x10) ? 0 : 1;
		reg[0x0031] = (uint8_t)((reg[0x0031] & ~1) | (asserted ? active : !active));
		reg[0x00E5] = booted() ? 0x03 : 0x00;
	}

	void write(uint16_t r, uint8_t v) {
		if (r >= sizeof reg) return;
		if (r == 0x0000) {
			if ((v & 1) == 0) { ++softResets; inReset = true; resetRegs(); }
			else if (inReset) { inReset = false; bootAt = nowUs() + bootMs * 1000u; resetRegs(); }
			reg[0] = v;
			updateGpio();
			return;
		}
		if (r == 0x0086) {
			if (v & 1) { asserted = false; updateGpio(); }
			return;
		}
		if (r == 0x0087) {
			reg[r] = v;
			if (v == 0x40 || v == 0x21 || v == 0x10) {
				mode = v; ranging = true; asserted = false;
				startModes.push_back(v);
				memcpy(image, reg, sizeof reg);
				nextAtUs = nowUs() + firstUs();
			} else if (v == 0) {
				ranging = false;
			}
			updateGpio();
			return;
		}
		if (ranging && r != 0x0031) ++writesWhileRanging;
		if (r == 0x0031) { reg[r] = (uint8_t)((v & ~1) | (reg[r] & 1)); return; }	// bit 0 is GPIO1's level
		if (r == 0x00E5 || r == 0x010F || r == 0x0110) return;	// read-only here
		reg[r] = v;
		if (r == 0x0030) updateGpio();
	}

	uint64_t budgetUs() const { return (uint64_t)budgetMs * 1000u; }
	uint64_t firstUs() const { return budgetMs ? budgetUs() : periodUs(); }
	// The inter-measurement period, as ST writes it: L1X ms * PLL * 1.075, L4CD ms * PLL * 1.055.
	uint64_t periodUs() const {
		uint64_t p = budgetUs();
		if (mode == 0x40) {
			const double factor = model == L1X ? 1.075 : 1.055;
			const double pllv = (double)(word(0x00DE) & 0x3FF);
			const uint64_t im = pllv > 0 ? (uint64_t)((double)dword(0x006C) / pllv / factor * 1000.0) : 0;
			if (im > p) p = im;
		}
		return p < 1000 ? 1000 : p;
	}

	void measure() {
		++results;
		resultAt.push_back(now);
		int16_t off = (int16_t)((uint16_t)(word(0x001E) << 3) >> 5);
		if (off > 1023) off = (int16_t)(off - 2048);
		int d = (int)targetMm + off;
		if (d < 0) d = 0;
		auto put = [this](uint16_t r, uint16_t w) { reg[r] = (uint8_t)(w >> 8); reg[r + 1] = (uint8_t)w; };
		reg[0x0089] = rawStatus;
		put(0x008C, (uint16_t)(spadCount << 8));
		put(0x008E, signalRaw);
		put(0x0090, ambientRaw);
		put(0x0092, sigmaRaw);
		put(0x0096, (uint16_t)d);
		put(0x0098, signalCorrRaw);
		asserted = true;
		updateGpio();
		if (onInterrupt) onInterrupt();
	}
};

#endif
