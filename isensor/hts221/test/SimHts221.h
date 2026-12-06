/*
 * SimHts221.h: an HTS221 at register level for host tests.
 *
 * What is modelled (from ST's hts221_reg.h and general knowledge, not the
 * datasheet): WHO_AM_I 0xBC; the calibration block 0x30..0x3F; CTRL_REG1
 * PD and ODR: while PD is set the chip makes a result every output
 * period on its own clock (clockScale stretches it) and sets T_DA and
 * H_DA in STATUS; reading HUMIDITY_OUT_H (0x29) clears H_DA and
 * TEMP_OUT_H (0x2B) clears T_DA; bit 7 of the register address makes a
 * read or write move on to the next register, without it every byte is
 * the same register. A power cut puts CTRL_REG1 back to 0.
 * AV_CONF's reset value (0x1B) is general knowledge.
 */
#ifndef SIM_HTS221_H_
#define SIM_HTS221_H_

#include <cmath>
#include <cstdint>
#include <vector>

struct SimHts221 {
	uint32_t now = 0;
	bool present = true;
	bool stuck = false;				// transfers never complete
	bool refuse = false;			// the transport can't start one
	double clockScale = 1.0;		// > 1: the chip's output period is longer
	double trueRh = 50.0, trueC = 22.0;
	bool forceRaw = false;			// put out forcedH/forcedT instead of the true values' counts
	int16_t forcedH = 0, forcedT = 0;
	uint8_t regs[256] = {0};
	std::vector<uint8_t> ctrl1Writes;
	int results = 0;				// results the chip made
	int multiByteWithoutIncrement = 0;
	uint32_t nextResult = 0;
	bool running = false;

	SimHts221() {
		regs[0x0F] = 0xBC;
		regs[0x10] = 0x1B;
		setCalibration(66, 151, 116, 354, -3000, 9000, 100, 4800);
	}
	// H0/H1 rH x2, T0/T1 degC x8 (10 bits), H0_T0_OUT, H1_T0_OUT, T0_OUT, T1_OUT.
	void setCalibration(uint8_t h0x2, uint8_t h1x2, uint16_t t0x8, uint16_t t1x8,
	                    int16_t h0out, int16_t h1out, int16_t t0out, int16_t t1out) {
		regs[0x30] = h0x2; regs[0x31] = h1x2;
		regs[0x32] = (uint8_t)t0x8; regs[0x33] = (uint8_t)t1x8;
		regs[0x34] = 0xA5;			// reserved: some value
		regs[0x35] = (uint8_t)(0xF0 | ((t0x8 >> 8) & 3) | (((t1x8 >> 8) & 3) << 2));	// upper bits reserved: set, to be ignored
		put16(0x36, h0out); regs[0x38] = 0x5A; regs[0x39] = 0x5A;
		put16(0x3A, h1out); put16(0x3C, t0out); put16(0x3E, t1out);
	}
	void put16(uint8_t r, int16_t v) { regs[r] = (uint8_t)((uint16_t)v & 0xFF); regs[r + 1] = (uint8_t)((uint16_t)v >> 8); }
	int16_t get16(uint8_t r) const { return (int16_t)(uint16_t)(regs[r] | (regs[r + 1] << 8)); }

	uint32_t odrMs() const {
		switch (regs[0x20] & 3) { case 1: return 1000; case 2: return 143; case 3: return 80; default: return 0; }
	}
	static int16_t sat16(double v) {
		v = std::floor(v + 0.5);
		return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
	}
	// The counts for the true values, on the chip's own calibration lines.
	int16_t rawFor(double y, double x0, double y0, double x1, double y1) const {
		return sat16(x0 + (y - y0) * (x1 - x0) / (y1 - y0));
	}
	double t0() const { return (((regs[0x35] & 3) << 8) | regs[0x32]) / 8.0; }
	double t1() const { return ((((regs[0x35] >> 2) & 3) << 8) | regs[0x33]) / 8.0; }
	int16_t rawH() const { return rawFor(trueRh, get16(0x36), regs[0x30] / 2.0, get16(0x3A), regs[0x31] / 2.0); }
	int16_t rawT() const { return rawFor(trueC, get16(0x3C), t0(), get16(0x3E), t1()); }

	void tick() {
		if (!present) return;
		const bool on = (regs[0x20] & 0x80) && odrMs();
		if (on && !running) { running = true; nextResult = now + (uint32_t)(odrMs() * clockScale); }
		if (!on) running = false;
		while (running && (int32_t)(now - nextResult) >= 0) {
			put16(0x28, forceRaw ? forcedH : rawH()); put16(0x2A, forceRaw ? forcedT : rawT());
			regs[0x27] |= 3;
			++results;
			nextResult += (uint32_t)(odrMs() * clockScale);
		}
	}
	void powerCut() { regs[0x20] = 0; regs[0x27] = 0; running = false; }

	void write(uint8_t reg, const uint8_t* p, unsigned len) {
		uint8_t r = reg & 0x7F;
		if (len > 1 && !(reg & 0x80)) ++multiByteWithoutIncrement;
		for (unsigned i = 0; i < len; ++i) {
			if (r == 0x20) { ctrl1Writes.push_back(p[i]); running = false; }
			if (r != 0x0F && r != 0x27 && !(r >= 0x28 && r <= 0x2B) && !(r >= 0x30)) regs[r] = p[i];
			if (reg & 0x80) ++r;
		}
		tick();
	}
	void read(uint8_t reg, uint8_t* p, unsigned len) {
		tick();
		uint8_t r = reg & 0x7F;
		if (len > 1 && !(reg & 0x80)) ++multiByteWithoutIncrement;
		for (unsigned i = 0; i < len; ++i) {
			p[i] = regs[r];
			if (r == 0x29) regs[0x27] &= (uint8_t)~2;
			if (r == 0x2B) regs[0x27] &= (uint8_t)~1;
			if (reg & 0x80) r = (uint8_t)((r + 1) & 0x7F);
		}
	}
};

#endif
