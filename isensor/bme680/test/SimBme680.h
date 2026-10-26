/*
 * SimBme680.h
 *
 * A simulated BME680 / BME688 for the host tests, at register level,
 * reached over I2C (register number, auto-increment reads, writes as
 * register/value pairs) or 4-wire SPI (7 bit address, bit 7 to read,
 * two pages chosen by status.spi_mem_page). Used by bme680_test.cpp
 * and bme680_ref_test.cpp (Bosch's API against the same chip).
 *
 * What it does, as Bosch's API expects of the chip: chip ID 0x61 at
 * 0xD0, variant at 0xF0, calibration at 0x8A/0xE1/0x00, a soft reset
 * (0xB6 to 0xE0) that clears the control registers and the page and
 * leaves the chip deaf for 2 ms, forced mode measurements started by a
 * ctrl_meas write that end after the measurement time plus the heater
 * time and fill field 0, ctrl_hum taking effect at the ctrl_meas write.
 * The raw readings are whatever the test sets. Writes to the control
 * registers while it measures are counted (the chip only takes
 * configuration in sleep mode).
 *
 * The 2 ms start-up and the measurement time are general knowledge
 * and Bosch's formula, not from the datasheet.
 */
#ifndef SIM_BME680_H_
#define SIM_BME680_H_

#include <stdint.h>
#include <string.h>
#include <vector>
#include <utility>

struct SimBme680 {
	uint8_t reg[256];
	uint32_t now = 0;				// the test's clock, ms
	bool present = true;
	bool stuck = false;				// transfers never complete (for the mock transports)
	bool refuse = false;			// the transport cannot start a transfer
	bool neverDone = false;			// measurements never finish
	bool heaterStable = true;		// the heater reaches its temperature in time
	uint32_t extraMs = 0;			// a measurement takes this much longer than the formula
	uint8_t chipId = 0x61;
	uint8_t variant = 0x00;			// 0 BME680, 1 BME688
	uint8_t reservedAfterReset[6] = {0, 0, 0, 0, 0, 0};	// 0x70..0x75 after a reset: bits the driver must keep

	// Raw readings for the next measurement.
	uint32_t adcT = 0x80000, adcP = 0x80000;
	uint16_t adcH = 0x8000, adcGas = 512;
	uint8_t gasRange = 0;

	// What happened.
	struct Trigger { uint8_t ctrlHum, ctrlMeas, config, gas0, gas1, resHeat0, gasWait0; uint32_t at; };
	std::vector<Trigger> triggers;
	std::vector<std::pair<uint8_t, uint8_t>> writes;	// register (I2C number), value
	int resets = 0, writesWhileMeasuring = 0, pageWrites = 0, ignoredWhileDeaf = 0;
	uint8_t coeff[42];

	SimBme680() { memset(reg, 0, sizeof reg); memset(coeff, 0, sizeof coeff); powerOn(); }

	void powerOn() {
		memset(reg, 0, sizeof reg);
		measuring = false; deafUntil = now; measIndex = 0; hum = 0;
		reg[0xD0] = chipId; reg[0xF0] = variant;
		applyCalib();
		resetControl();
	}

	void setCalib(const uint8_t c[42]) { memcpy(coeff, c, 42); applyCalib(); }

	int count(uint8_t r) const { int n = 0; for (auto& w : writes) if (w.first == r) ++n; return n; }
	bool deaf() const { return !present || (int32_t)(now - deafUntil) < 0; }
	bool isMeasuring() { tick(); return measuring; }

	// ---- register level -----------------------------------------------------
	void write(uint8_t r, uint8_t v) {
		tick();
		if (deaf()) { ++ignoredWhileDeaf; return; }
		writes.push_back({r, v});
		if (r == 0xE0) { if (v == 0xB6) reset(); return; }
		if (r >= 0x50 && r <= 0x75 && measuring) { ++writesWhileMeasuring; return; }
		if (r == 0x73) ++pageWrites;
		if (r >= 0x80 || r < 0x50) return;	// calibration, ID and results are read-only
		reg[r] = v;
		if (r == 0x74 && (v & 0x03) == 0x01) start();
	}
	uint8_t read(uint8_t r) {
		tick();
		if (deaf()) return 0;
		reg[0xD0] = chipId; reg[0xF0] = variant;
		return reg[r];
	}

	// ---- I2C ------------------------------------------------------------------
	// false: no acknowledge.
	bool i2cWrite(uint8_t r, const uint8_t* p, uint32_t n) {
		tick();
		if (deaf()) return false;
		// register, value, register, value ...: the first register is given apart
		write(r, p[0]);
		for (uint32_t i = 1; i + 1 < n; i += 2) write(p[i], p[i + 1]);
		return true;
	}
	bool i2cRead(uint8_t r, uint8_t* p, uint32_t n) {
		tick();
		if (deaf()) return false;
		for (uint32_t i = 0; i < n; ++i) p[i] = read((uint8_t)(r + i));
		return true;
	}

	// ---- SPI ------------------------------------------------------------------
	// One chip-select low to high. tx[0] is the address byte.
	void spi(const uint8_t* tx, uint8_t* rx, uint32_t n) {
		if (rx) for (uint32_t i = 0; i < n; ++i) rx[i] = 0xFF;
		if (n == 0) return;
		tick();
		if (tx[0] & 0x80) {						// read, auto-increment within the page
			uint8_t a = tx[0] & 0x7F;
			for (uint32_t i = 1; i < n; ++i, a = (uint8_t)((a + 1) & 0x7F))
				if (rx) rx[i] = deaf() ? 0 : read(spiReg(a));
		} else {								// address, value pairs
			for (uint32_t i = 0; i + 1 < n; i += 2) write(spiReg(tx[i] & 0x7F), tx[i + 1]);
		}
	}
	// The I2C register a 7 bit SPI address reaches in the current page.
	// The status register (0x73) is there in both.
	uint8_t spiReg(uint8_t a) const {
		if (a == 0x73) return 0x73;
		return (reg[0x73] & 0x10) ? a : (uint8_t)(a | 0x80);
	}

	// ---- the measurement --------------------------------------------------------
	static uint32_t gasWaitMs(uint8_t g) { return (uint32_t)(g & 0x3F) << (2 * (g >> 6)); }
	bool gasRequested() const {
		const uint8_t run = (reg[0x71] >> 4) & 0x03;
		const bool heaterOn = !(reg[0x70] & 0x08);
		return heaterOn && (variant == 1 ? run == 2 : run == 1);
	}
	void start() {
		if (measuring) return;
		hum = reg[0x72] & 0x07;				// ctrl_hum takes effect now
		Trigger t = {reg[0x72], reg[0x74], reg[0x75], reg[0x70], reg[0x71], reg[0x5A], reg[0x64], now};
		triggers.push_back(t);
		static const uint8_t cycles[8] = {0, 1, 2, 4, 8, 16, 16, 16};
		const uint8_t osT = reg[0x74] >> 5, osP = (reg[0x74] >> 2) & 7;
		uint32_t us = (cycles[osT] + cycles[osP] + cycles[hum]) * 1963u + 477u * 9 + 1000u;
		if (gasRequested()) us += gasWaitMs(reg[0x64]) * 1000u;
		doneAt = now + (us + 999) / 1000 + extraMs;
		measuring = true;
		reg[0x1D] = 0x20 | (gasRequested() ? 0x40 : 0);	// measuring, gas_measuring, no new_data
	}
	void tick() {
		if (!measuring || neverDone || (int32_t)(now - doneAt) < 0) return;
		measuring = false;
		const uint8_t osT = reg[0x74] >> 5, osP = (reg[0x74] >> 2) & 7;
		const uint32_t t = osT ? adcT : 0x80000, p = osP ? adcP : 0x80000;
		const uint16_t h = hum ? adcH : 0x8000;
		reg[0x1D] = 0x80;						// new_data, gas index 0
		reg[0x1E] = measIndex++;
		reg[0x1F] = (uint8_t)(p >> 12); reg[0x20] = (uint8_t)(p >> 4); reg[0x21] = (uint8_t)((p & 0x0F) << 4);
		reg[0x22] = (uint8_t)(t >> 12); reg[0x23] = (uint8_t)(t >> 4); reg[0x24] = (uint8_t)((t & 0x0F) << 4);
		reg[0x25] = (uint8_t)(h >> 8); reg[0x26] = (uint8_t)h;
		reg[0x2A] = reg[0x2B] = reg[0x2C] = reg[0x2D] = 0;
		const bool gas = gasRequested();
		const bool stab = gas && heaterStable && reg[0x5A] != 0;
		const uint8_t lsb = (uint8_t)(((adcGas & 0x03) << 6) | (gas ? 0x20 : 0) | (stab ? 0x10 : 0) | (gasRange & 0x0F));
		if (variant == 1) { reg[0x2C] = (uint8_t)(adcGas >> 2); reg[0x2D] = lsb; }
		else              { reg[0x2A] = (uint8_t)(adcGas >> 2); reg[0x2B] = lsb; }
		reg[0x74] &= (uint8_t)~0x03;			// back to sleep
	}

private:
	bool measuring = false;
	uint32_t doneAt = 0, deafUntil = 0;
	uint8_t measIndex = 0, hum = 0;

	void applyCalib() {
		memcpy(&reg[0x8A], &coeff[0], 23);
		memcpy(&reg[0xE1], &coeff[23], 14);
		memcpy(&reg[0x00], &coeff[37], 5);
	}
	void resetControl() {
		for (int r = 0x1D; r <= 0x75; ++r) reg[r] = 0;
		for (int i = 0; i < 6; ++i) reg[0x70 + i] = reservedAfterReset[i];
	}
	void reset() {
		++resets;
		measuring = false;
		resetControl();
		deafUntil = now + 2;
	}
};

#endif
