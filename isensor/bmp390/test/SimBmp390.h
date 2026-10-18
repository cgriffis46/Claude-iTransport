/*
 * SimBmp390.h
 *
 * A simulated BMP390 (or BMP388) for the host tests, at register level
 * over I2C: register number, auto-increment reads, writes as register
 * then value (and further register/value pairs, as Bosch's API sends a
 * burst). Used by bmp390_test.cpp and bmp390_ref_test.cpp (Bosch's API
 * against the same chip).
 *
 * What it does, as Bosch's BMP3 Sensor API expects of the chip: chip ID
 * at 0x00, 21 calibration bytes at 0x31, cmd_rdy (status bit 4) while it
 * can take a command, a soft reset (0xB6 to 0x7E) that puts the control
 * registers back and leaves the chip deaf for 2 ms, and forced
 * measurements started by a PWR_CTRL write (mode 01 or 10) that end
 * after Bosch's measurement time and set drdy_press/drdy_temp, which a
 * read of the data registers clears, the mode back to sleep. The raw
 * readings are whatever the test sets. The reset values (OSR 0x02) and
 * the data-ready bits clearing on a data read are general knowledge.
 */
#ifndef SIM_BMP390_H_
#define SIM_BMP390_H_

#include <stdint.h>
#include <string.h>
#include <vector>
#include <utility>

struct SimBmp390 {
	uint8_t reg[128];
	uint32_t now = 0;				// the test's clock, ms
	bool present = true;
	bool stuck = false;				// transfers never complete (for the mock transports)
	bool refuse = false;			// the transport cannot start a transfer
	bool neverDone = false;			// measurements never finish
	bool cmdNotReady = false;		// cmd_rdy never set
	bool cmdErrOnReset = false;		// the reset command reports cmd_err
	uint32_t extraUs = 0;			// a measurement takes this much longer than Bosch's formula
	uint8_t chipId = 0x60;

	uint32_t adcT = 0x800000, adcP = 0x600000;	// raw readings for the next measurement
	uint8_t calib[21];

	// What happened
	std::vector<std::pair<uint8_t, uint8_t>> writes;
	struct Trigger { uint8_t pwr, osr, config; uint32_t at; };
	std::vector<Trigger> triggers;
	int resets = 0, ignoredWhileDeaf = 0, writesWhileMeasuring = 0;

	SimBmp390() { memset(calib, 0, sizeof calib); powerOn(); }

	void powerOn() {
		memset(reg, 0, sizeof reg);
		lastNow_ = now;
		measuring = false; deafUntilUs = nowUs(); doneAtUs = 0;
		reg[0x00] = chipId;
		memcpy(&reg[0x31], calib, 21);
		resetControl();
	}
	void setCalib(const uint8_t c[21]) { memcpy(calib, c, 21); memcpy(&reg[0x31], calib, 21); }
	int count(uint8_t r) const { int n = 0; for (auto& w : writes) if (w.first == r) ++n; return n; }

	// ---- I2C ------------------------------------------------------------
	bool i2cWrite(uint8_t r, const uint8_t* buf, uint16_t len) {
		tick();
		if (!present) return false;
		if (len == 0) return true;
		write(r, buf[0]);
		for (uint16_t i = 1; i + 1 < len; i += 2) write(buf[i], buf[i + 1]);	// Bosch's interleaved burst
		return true;
	}
	bool i2cRead(uint8_t r, uint8_t* buf, uint16_t len) {
		tick();
		if (!present) return false;
		if (deaf()) { memset(buf, 0xFF, len); ++ignoredWhileDeaf; return false; }
		for (uint16_t i = 0; i < len; ++i) buf[i] = reg[(uint8_t)(r + i) & 0x7F];
		if (r <= 0x09 && r + len > 0x04) reg[0x03] &= (uint8_t)~0x60;	// a data read clears drdy
		return true;
	}

private:
	bool measuring = false;
	uint64_t deafUntilUs = 0, doneAtUs = 0;
	// The test's ms clock may wrap; the chip's own time doesn't.
	mutable uint32_t lastNow_ = 0; mutable uint64_t us_ = 0;
	uint64_t nowUs() const { us_ += (uint64_t)(uint32_t)(now - lastNow_) * 1000u; lastNow_ = now; return us_; }
	bool deaf() const { return nowUs() < deafUntilUs; }

	void resetControl() {
		reg[0x02] = 0;			// ERR
		reg[0x03] = cmdNotReady ? 0x00 : 0x10;	// cmd_rdy
		reg[0x1B] = 0x00;		// PWR_CTRL: sleep
		reg[0x1C] = 0x02;		// OSR
		reg[0x1D] = 0x00;		// ODR
		reg[0x1F] = 0x00;		// CONFIG
	}

	void write(uint8_t r, uint8_t v) {
		if (deaf()) { ++ignoredWhileDeaf; return; }
		writes.push_back({r, v});
		if (r == 0x7E) {
			if (v == 0xB6) {
				++resets;
				measuring = false;
				resetControl();
				deafUntilUs = nowUs() + 2000;
				if (cmdErrOnReset) reg[0x02] = 0x02;
			}
			return;
		}
		if (measuring && (r == 0x1B || r == 0x1C || r == 0x1F)) { ++writesWhileMeasuring; return; }
		if (r == 0x1B || r == 0x1C || r == 0x1D || r == 0x1F) reg[r] = v;
		if (r == 0x1B) {
			const uint8_t mode = (uint8_t)((v >> 4) & 0x03);
			if (mode == 0x01 || mode == 0x02) startMeasurement();
		}
	}

	void startMeasurement() {
		const uint8_t osrP = reg[0x1C] & 0x07, osrT = (reg[0x1C] >> 3) & 0x07;
		uint32_t us = 234;
		if (reg[0x1B] & 0x01) us += 392 + (2000u << osrP);
		if (reg[0x1B] & 0x02) us += 313 + (2000u << osrT);
		triggers.push_back({reg[0x1B], reg[0x1C], reg[0x1F], now});
		measuring = true;
		reg[0x03] &= (uint8_t)~0x60;
		doneAtUs = nowUs() + us + extraUs;
	}

public:
	void tick() {
		if (measuring && !neverDone && nowUs() >= doneAtUs) {
			measuring = false;
			if (reg[0x1B] & 0x01) {
				reg[0x04] = (uint8_t)adcP; reg[0x05] = (uint8_t)(adcP >> 8); reg[0x06] = (uint8_t)(adcP >> 16);
				reg[0x03] |= 0x20;
			}
			if (reg[0x1B] & 0x02) {
				reg[0x07] = (uint8_t)adcT; reg[0x08] = (uint8_t)(adcT >> 8); reg[0x09] = (uint8_t)(adcT >> 16);
				reg[0x03] |= 0x40;
			}
			reg[0x1B] &= (uint8_t)~0x30;	// forced mode ends in sleep
		}
	}
};

#endif
