/*
 * SimVl53l8cx.h
 *
 * A simulated VL53L8CX on SPI, byte by byte: chip-select low, a 2-byte
 * address (bit 15 set to write), then data to or from consecutive
 * addresses. Used by vl53l8cx_test.cpp and vl53l8cx_ref_test.cpp (ST's ULD
 * on the same chip).
 *
 * asL7() makes it a VL53L7CX (vl53l7cx's tests, ST's ULD 1.2.3), on I2C:
 * i2cWrite() and i2cRead() (the index, then data, as the datasheet draws
 * it; a 2-byte write only sets the index). Where the L7CX differs:
 * revision 0x02; FW access is page 2 0x03 = 0x0D, page 1 0x21 bit 4 set a
 * ms later; the MCU boots only after page 1 0x20 was written 7 then 6
 * (made up: ST's code wakes it so); after the MCU reset 0x06 bit 7 and
 * 0x07 = 0 (anything else ST's error: bootError), no checksum; the DCI
 * indices ST's vl53l7cx_api.h has (ix()); no laser safety flag.
 *
 * ST publishes no register map or firmware protocol; this answers as ST's
 * ULD 1.3.0 expects, and makes up what the ULD doesn't pin down (marked
 * "made up"): every boot and command time, the DCI's starting values, the
 * NVM's offset data, how the firmware checks itself (here: the bytes it
 * was given against ST's firmware), the bytes of a frame the ULD doesn't
 * read, and what a refused command does (here: the MCU error byte).
 *
 *  - 0x7FFF selects a page (any page), when a transfer starts there. Page 0: 0x00 = 0xF0 and 0x01 = 0x0C
 *    (is_alive()); 0x06/0x07 the GO2 status bytes; 0x0A = 0x01 ends the
 *    reboot, and 0x06 reads 1 bootMs later. Page 1: 0x06 = 0x01 gives FW
 *    access, 0x21 reads 4 a ms later. Pages 9, 10, 11 take the firmware.
 *    Page 0 0x0B written 0 then 1 resets the MCU: if the firmware written
 *    was ST's, 0x06 bit 7 and 0x07 bit 0 come up mcuBootMs later and page 2
 *    0x2FFC holds ST's checksum (0x0C0B6C9E); otherwise it doesn't boot.
 *  - Page 2 0x2C00..0x2FFF is the command area: a write whose last byte is
 *    0x2FFF is a command (with the writes just before it that led up to
 *    it without a gap: ST's L7CX code sends a command in 32 byte I2C
 *    pieces, each with its own index), taken by where it starts (the NVM read, the
 *    offset, crosstalk and default configuration, a DCI read or write, the
 *    start), answered after cmdMs at 0x2C00 (status: [1] = 3, or [0] = 2
 *    for the NVM) and 0x2C04 (data). Anything else sets byte 2 to 0x7F.
 *  - The DCI: a store of values by index, in the firmware's byte order,
 *    some made-up starting values, written and read by those commands.
 *    0x5440 bytes 8..9 give the frame size the output list makes;
 *    0xE0C4 byte 6 the laser safety fault.
 *  - Ranging: a frame every 1000 / frequency ms, at page 2 0x0000: the
 *    stream count, 0x05, 0x05, 0x10, the header ID, then the blocks the
 *    output list enables (sized as listed), the footer ID. The values are
 *    the scene's (rawX arrays, as the firmware's raw units). Page 0 0x15 =
 *    0x16 and 0x14 = 0x01 stop the MCU (0x06 bit 7, 0x07 = 0x84).
 */
#ifndef SIM_VL53L8CX_H_
#define SIM_VL53L8CX_H_

#include <stdint.h>
#include <string.h>
#include <map>
#include <vector>
#include <functional>
#include "Vl53l8cxBuffers.h"

struct SimVl53l8cx {
	uint8_t page[16][0x8000];
	uint8_t curPage = 0;
	uint32_t now = 0;				// the test's clock, ms

	// Faults
	bool present = true;			// absent: MISO reads 0xFF, nothing heard
	bool neverBoots = false;		// 0x06 never 1 after the reboot
	bool noFwAccess = false;		// page 1 0x21 never 4
	bool corruptFirmware = false;	// a byte of the firmware lost on the way in
	bool commandsHang = false;		// commands never answered
	bool laserFault = false;
	bool wrongSize = false;			// 0x5440 gives another frame size
	bool framesStop = false;
	bool go2Error = false;			// the next frames carry a GO2 error (status 0x80, byte 2 the error)
	bool corruptNextFrame = false;	// footer ID differs, once
	uint8_t bootError = 0;			// L7CX: GO2 status 1 after the MCU boot (0 is fine)

	// Which chip (asL7())
	bool l7 = false;
	const uint8_t* fwRef = VL53L8CX_FIRMWARE;
	void asL7(const uint8_t* firmware) { l7 = true; fwRef = firmware; powerOn(); }
	// An L8CX DCI or block index as this chip has it (ST's vl53l7cx_api.h).
	uint16_t ix(uint16_t l8) const {
		if (!l7) return l8;
		switch (l8) {
		case 0xD964: return 0xCD5C; case 0xD968: return 0xCD60; case 0xD970: return 0xCD68;
		case 0xD980: return 0xCD78; case 0xDB80: return 0xCF78;
		case 0xDB84: return 0xCF7C; case 0xDBC4: return 0xCFBC; case 0xDEC4: return 0xD2BC;
		case 0xDF44: return 0xD33C; case 0xE044: return 0xD43C; case 0xE084: return 0xD47C;
		default: return l8;
		}
	}

	// Timing (made up)
	uint32_t bootMs = 2, fwAccessMs = 1, mcuBootMs = 3, cmdMs = 1;

	// The scene: raw firmware values per zone/target, up to 64 x 4
	int8_t siliconTemp = 31;
	uint32_t rawAmbient[64], rawSpads[64], rawSignal[256];
	uint8_t nbTarget[64], rawReflect[256], status[256];
	uint16_t rawSigma[256];
	int16_t rawDistance[256];
	uint8_t nvm[492];				// the offset data the NVM command returns (made up)

	// What happened
	int csCount = 0, firmwareBytes = 0, mcuBoots = 0, frames = 0, refused = 0, stops = 0, starts = 0;
	int commandsWhileRanging = 0, framesWhileStopped = 0;
	int badIndex = 0;								// I2C indices past 0x7FFF
	std::vector<uint32_t> regWrites;				// every one-byte write, in order: page << 24 | address << 8 | value
	std::vector<std::vector<uint8_t>> offsets, xtalks, configs;	// as sent
	std::map<uint16_t, std::vector<uint8_t>> dci;				// the store, the firmware's byte order
	std::vector<uint16_t> dciWrites;							// indices, in order
	std::function<void()> onInterrupt;							// INT falling

	SimVl53l8cx() {
		for (int z = 0; z < 64; ++z) {
			rawAmbient[z] = 2048u * 3; rawSpads[z] = 0x1200u; nbTarget[z] = 1;
		}
		for (int k = 0; k < 256; ++k) {
			rawSignal[k] = 2048u * 400; rawReflect[k] = 2 * 20; status[k] = 5;
			rawSigma[k] = 128 * 3; rawDistance[k] = (int16_t)(4 * 750);
		}
		for (int k = 0; k < 488 + 4; ++k) nvm[k] = (uint8_t)(k * 37 + 11);	// made up
		powerOn();
	}

	void powerOn() {
		memset(page, 0, sizeof page);
		curPage = 0; lastNow_ = now;
		page[0][0x00] = 0xF0; page[0][0x01] = l7 ? 0x02 : 0x0C;
		woke7 = woke6 = false; i2cIndex = 0; runStart = runEnd = 0;
		booting = false; bootAt = 0; fwAccess = false; fwAccessAt = 0; mcuRunning = false; mcuAt = 0;
		reset0B = false; ranging = false; mcuStopped = false; cmdPending = false; stream = 0;
		fwImage.assign(0x15000, 0);
		dci.clear();
		dciDefaults();
	}
	void lpn(bool high) { if (!high) { lpnLow = true; } else if (lpnLow) { lpnLow = false; powerOn(); } }
	bool isRanging() const { return ranging; }
	std::vector<uint8_t> dciHost(uint16_t idx) const {	// a DCI value in ST's host order
		auto it = dci.find(idx);
		std::vector<uint8_t> v = it == dci.end() ? std::vector<uint8_t>() : it->second;
		swap(v.data(), (uint32_t)v.size());
		return v;
	}
	uint8_t zones() const { std::vector<uint8_t> z = dciHost(0x5450); return z.size() >= 2 ? (uint8_t)(z[0] * z[1]) : 0; }
	uint8_t frequency() const { std::vector<uint8_t> f = dciHost(0x5458); return f.size() >= 2 ? f[1] : 0; }

	// ---- SPI ------------------------------------------------------------
	void select() { tick(); ++csCount; pos = 0; }
	void deselect() {
		if (writing && pos == 3) regWrites.push_back((uint32_t)curPage << 24 | (uint32_t)wStart << 8 | lastByte);
		if (writing && pos > 2) endWrite();
		writing = false; pos = 0;
	}
	uint8_t xfer(uint8_t mosi) {
		if (!present || lpnLow) return 0xFF;
		uint8_t miso = 0;
		if (pos == 0) { addr = (uint16_t)(mosi << 8); }
		else if (pos == 1) {
			addr |= mosi; writing = (addr & 0x8000) != 0; addr &= 0x7FFF;
			if (writing) { wStart = addr; wLen = 0; }
		} else if (writing) {
			write(addr, mosi); ++addr; ++wLen; lastByte = mosi;
		} else {
			miso = read(addr); ++addr;
		}
		++pos;
		return miso;
	}

	// ---- I2C (the L7CX) -------------------------------------------------
	// A write: the index, then data (a 2-byte write only sets the index).
	// A read: from the index, which moves on. false: no ACK.
	bool i2cWrite(const uint8_t* b, uint32_t n) {
		if (!present || lpnLow || n < 2) return false;
		if (b[0] & 0x80) { ++badIndex; return false; }	// past 0x7FFF: refused (made up; SPI's write bit sent on I2C)
		i2cIndex = (uint16_t)((b[0] << 8) | b[1]);
		if (n == 2) { tick(); return true; }
		select(); xfer((uint8_t)(b[0] | 0x80)); xfer(b[1]);
		for (uint32_t i = 2; i < n; ++i) xfer(b[i]);
		deselect();
		return true;
	}
	bool i2cRead(uint8_t* out, uint32_t n) {
		if (!present || lpnLow) return false;
		select(); xfer((uint8_t)((i2cIndex >> 8) & 0x7F)); xfer((uint8_t)i2cIndex);
		for (uint32_t i = 0; i < n; ++i) out[i] = xfer(0x00);
		deselect();
		i2cIndex = (uint16_t)(i2cIndex + n);
		return true;
	}

	// The test's clock moves the chip on: boots, answers, frames.
	void tick() {
		const uint64_t t = nowUs();
		if (booting && !neverBoots && t >= bootAt) { booting = false; page[0][0x06] = 0x01; }
		if (fwAccessAt && !noFwAccess && t >= fwAccessAt) { fwAccessAt = 0; if (l7) page[1][0x21] |= 0x10; else page[1][0x21] = 0x04; }
		if (mcuAt && t >= mcuAt) {
			mcuAt = 0;
			if (memcmp(fwImage.data(), fwRef, 0x15000) == 0 && (!l7 || woke6)) {
				mcuRunning = true; ++mcuBoots;
				if (l7) {
					page[0][0x06] = 0x81; page[0][0x07] = bootError;
					if (bootError) mcuRunning = false;
				} else {
					page[0][0x06] = 0x81; page[0][0x07] = 0x01;
					const uint8_t sum[4] = {0x0C, 0x0B, 0x6C, 0x9E};
					memcpy(&page[2][0x2FFC], sum, 4);
				}
			}
		}
		if (cmdPending && !commandsHang && t >= cmdAt) {
			cmdPending = false;
			memcpy(&page[2][0x2C00], cmdStatus, 4);
		}
		while (ranging && !mcuStopped && !framesStop && t >= frameAt) {
			makeFrame();
			const uint8_t hz = frequency() ? frequency() : 1;
			frameAt += 1000000u / hz;
		}
	}

private:
	bool lpnLow = false, booting = false, fwAccess = false, mcuRunning = false, reset0B = false;
	bool ranging = false, mcuStopped = false, cmdPending = false, writing = false, woke7 = false, woke6 = false;
	uint16_t i2cIndex = 0;
	uint32_t runStart = 0, runEnd = 0;
	uint8_t lastByte = 0;
	uint64_t bootAt = 0, fwAccessAt = 0, mcuAt = 0, cmdAt = 0, frameAt = 0;
	uint16_t addr = 0, wStart = 0; uint32_t wLen = 0; int pos = 0;
	uint8_t cmdStatus[4] = {0, 0, 0, 0};
	uint8_t stream = 0;
	int framesSinceStart = 0;
	std::vector<uint8_t> fwImage;
	mutable uint32_t lastNow_ = 0; mutable uint64_t us_ = 0;
	uint64_t nowUs() const { us_ += (uint64_t)(uint32_t)(now - lastNow_) * 1000u; lastNow_ = now; return us_; }

	static void swap(uint8_t* b, uint32_t n) {
		for (uint32_t i = 0; i + 3 < n; i += 4) { uint8_t t = b[i]; b[i] = b[i + 3]; b[i + 3] = t; t = b[i + 1]; b[i + 1] = b[i + 2]; b[i + 2] = t; }
	}
	void setHost(uint16_t idx, std::vector<uint8_t> host) { swap(host.data(), (uint32_t)host.size()); dci[idx] = host; }

	// Starting values (made up, apart from those ST's documentation and
	// code imply: 4x4, 1 Hz, strongest first, one target)
	void dciDefaults() {
		setHost(0x5450, {4, 4, 0x21, 0x33, 8, 8, 0x5A, 0xA5});						// zone configuration
		setHost(0xAD38, {1, 2, 3, 4, 64, 6, 64, 8, 9, 4, 11, 12, 13, 14, 15, 16});	// DSS
		setHost(0x5458, {0x10, 1, 0x20, 0x30});										// frequency: [1]
		setHost(0x545C, {0x88, 0x13, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16});	// 5000 us
		setHost(0xAD30, {0x44, 3, 0x55, 2, 0x66, 0x77, 0x88, 0x99});					// ranging mode
		setHost(0xAED8, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 12, 15, 16});		// sharpener: [0x0D]
		setHost(0xAE64, {2, 0x11, 0x22, 0x33});										// target order
		setHost(0x5478, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 1, 14, 15, 16});		// targets: [0x0C]
		setHost(ix(0xD964), {1, 0, 0, 0});												// single range
		setHost(0xE0C4, {0, 0, 0, 0, 0, 0, 0, 0});										// laser: [6]
	}

	uint8_t read(uint16_t a) {
		if (a == 0x7FFF) return curPage;
		if (curPage == 2 && a < 0x2C00) return page[2][a];	// the frame
		return page[curPage & 15][a];
	}

	void write(uint16_t a, uint8_t v) {
		// 0x7FFF selects the page when a transfer starts there; a firmware
		// page's last byte (ST writes 0x8000 bytes from 0) is the page's
		// (an assumption: ST's code implies it, the datasheet wasn't read)
		if (a == 0x7FFF && wLen == 0) { curPage = v; return; }
		const uint8_t p = curPage & 15;
		if (p == 9 || p == 10 || p == 11) {
			const uint32_t off = (uint32_t)(p - 9) * 0x8000u + a;
			if (off < fwImage.size()) {
				if (corruptFirmware && off == 0x1234) v ^= 0x40;
				fwImage[off] = v; ++firmwareBytes;
			}
			return;
		}
		page[p][a] = v;
		if (p == 0 && a == 0x0A && v == 0x01) { booting = true; bootAt = nowUs() + bootMs * 1000u; page[0][0x06] = 0; }
		if (!l7 && p == 1 && a == 0x06 && v == 0x01) { fwAccess = true; fwAccessAt = nowUs() + fwAccessMs * 1000u; }
		if (l7 && p == 2 && a == 0x03 && v == 0x0D) { fwAccess = true; fwAccessAt = nowUs() + fwAccessMs * 1000u; }
		if (l7 && p == 1 && a == 0x20) { if (v == 0x07) woke7 = true; else if (v == 0x06 && woke7) woke6 = true; }
		if (p == 0 && a == 0x0B) {
			if (v == 0x00) reset0B = true;
			else if (v == 0x01 && reset0B) { reset0B = false; mcuRunning = false; page[0][0x06] = 0; page[0][0x07] = 0; mcuAt = nowUs() + mcuBootMs * 1000u; }
		}
		if (p == 0 && a == 0x14) {
			if (v == 0x01 && page[0][0x15] == 0x16) {
				++stops; ranging = false; mcuStopped = true;
				page[0][0x06] |= 0x80; page[0][0x07] = 0x84;
			} else if (v == 0x00) {
				mcuStopped = false;
			}
		}
	}

	// A write ended: a command if its last byte was page 2 0x2FFF.
	void endWrite() {
		if ((curPage & 15) != 2 || !mcuRunning) return;
		const uint32_t end = (uint32_t)wStart + wLen;
		if (wStart != runEnd) runStart = wStart;	// a run of writes, each where the last ended
		runEnd = end;
		if (end != 0x3000) return;
		runEnd = 0;
		const uint16_t wStart = (uint16_t)runStart;	// the whole command
		const uint32_t wLen = end - runStart;
		if (ranging && framesSinceStart > 0) ++commandsWhileRanging;	// ST's start reads two DCI values after the start itself
		const uint8_t* c = &page[2][wStart];
		uint8_t st[4] = {0, 3, 0, 0};
		if (wStart == 0x2FD8 && wLen == 40 && memcmp(c, VL53L8CX_GET_NVM_CMD, 40) == 0	/* ST's L7CX command is the same */) {
			memcpy(&page[2][0x2C04], nvm, sizeof nvm);
			st[0] = 2; st[1] = 0;
		} else if (wStart == 0x2E18 && wLen == 488) {
			offsets.push_back(std::vector<uint8_t>(c, c + 488));
		} else if (wStart == 0x2CF8 && wLen == 776) {
			xtalks.push_back(std::vector<uint8_t>(c, c + 776));
		} else if (wStart == 0x2C34 && wLen == 972) {
			configs.push_back(std::vector<uint8_t>(c, c + 972));
		} else if (wStart == 0x2FFC && wLen == 4 && c[0] == 0 && c[1] == 3 && c[2] == 0 && c[3] == 0) {
			startRanging();
		} else if (wStart == 0x2FF4 && wLen == 12 && c[4] == 0 && c[5] == 0 && c[6] == 0 && c[7] == 0x0F
				&& c[8] == 0 && c[9] == 0x02 && c[10] == 0 && c[11] == 0x08) {
			dciRead((uint16_t)((c[0] << 8) | c[1]), (uint16_t)((c[2] << 4) | (c[3] >> 4)));
		} else if (wLen >= 12 && dciWriteOk(c, wLen)) {
			const uint16_t idx = (uint16_t)((c[0] << 8) | c[1]);
			dci[idx] = std::vector<uint8_t>(c + 4, c + wLen - 8);
			dciWrites.push_back(idx);
		} else {
			++refused; st[2] = 0x7F;	// made up: the MCU error ST's poll looks for
		}
		answer(st);
	}

	static bool dciWriteOk(const uint8_t* c, uint32_t len) {
		const uint32_t size = ((uint32_t)c[2] << 4) | (c[3] >> 4);
		const uint8_t* f = c + len - 8;
		return size + 12 == len && f[0] == 0 && f[1] == 0 && f[2] == 0 && f[3] == 0x0F && f[4] == 0x05 && f[5] == 0x01
			&& f[6] == (uint8_t)((size + 8) >> 8) && f[7] == (uint8_t)(size + 8);
	}

	void answer(const uint8_t st[4]) {
		memset(&page[2][0x2C00], 0, 4);		// busy until answered
		memcpy(cmdStatus, st, 4);
		cmdPending = true;
		cmdAt = nowUs() + cmdMs * 1000u;
	}

	void dciRead(uint16_t idx, uint16_t size) {
		std::vector<uint8_t> v(size, 0);
		auto it = dci.find(idx);
		if (it != dci.end()) for (size_t i = 0; i < size && i < it->second.size(); ++i) v[i] = it->second[i];
		if (idx == 0x5440) {	// the frame size, in host order bytes 8..9
			std::vector<uint8_t> h(12, 0);
			const uint32_t n = frameSize() + (wrongSize ? 4 : 0);
			h[8] = (uint8_t)n; h[9] = (uint8_t)(n >> 8);
			swap(h.data(), 12); v = h; v.resize(size, 0);
		}
		if (idx == 0xE0C4 && laserFault && !l7 && size > 6) {
			std::vector<uint8_t> h(dciHost(idx)); h.resize(size, 0); h[6] = 1; swap(h.data(), size); v = h;
		}
		uint8_t* out = &page[2][0x2C04];
		out[0] = (uint8_t)(idx >> 8); out[1] = (uint8_t)idx; out[2] = (uint8_t)(size >> 4); out[3] = (uint8_t)(size << 4);
		memcpy(out + 4, v.data(), size);
		memset(out + 4 + size, 0, 8);
	}

	// The blocks the output list enables, as listed (start excluded).
	struct Block { uint32_t header, bytes; };
	std::vector<Block> blocks() const {
		std::vector<Block> out;
		const std::vector<uint8_t> list = dciHost(ix(0xD980)), en = dciHost(ix(0xD970));
		if (list.size() < 48 || en.size() < 16) return out;
		const uint32_t enables = list.empty() ? 0 : (uint32_t)(en[0] | (en[1] << 8) | (en[2] << 16) | ((uint32_t)en[3] << 24));
		for (uint32_t i = 1; i < 12; ++i) {
			if ((enables & (1u << i)) == 0) continue;
			const uint32_t w = (uint32_t)(list[4 * i] | (list[4 * i + 1] << 8) | (list[4 * i + 2] << 16) | ((uint32_t)list[4 * i + 3] << 24));
			const uint32_t type = w & 0xF, size = (w >> 4) & 0xFFF;
			out.push_back({w, (type >= 1 && type < 0xD) ? type * size : size});
		}
		return out;
	}
	uint32_t frameSize() const {
		uint32_t n = 12 + 4 + 12;	// frame header, start block, footer
		for (const Block& b : blocks()) n += 4 + b.bytes;
		return n;
	}

	void startRanging() {
		ranging = true; ++starts; framesSinceStart = 0;
		frameAt = nowUs() + 1000000u / (frequency() ? frequency() : 1);
		page[2][0x2FFC] = 0; page[2][0x2FFD] = 3;	// the auto-stop flag reads the start command's bytes
	}

	// One frame at page 2 0x0000, in the firmware's byte order.
	void makeFrame() {
		++frames; ++framesSinceStart;
		stream = (uint8_t)(stream == 254 ? 0 : stream + 1);
		std::vector<uint8_t> f;
		auto word = [&f](uint32_t w) { f.push_back((uint8_t)(w >> 24)); f.push_back((uint8_t)(w >> 16)); f.push_back((uint8_t)(w >> 8)); f.push_back((uint8_t)w); };
		// host-order bytes into the firmware's order
		auto data = [&f](const std::vector<uint8_t>& host) {
			for (size_t i = 0; i < host.size(); i += 4) for (int j = 3; j >= 0; --j) f.push_back(i + j < host.size() ? host[i + j] : 0);
		};
		const uint16_t id = (uint16_t)(0x4000 + frames);
		f.push_back(stream); f.push_back(0x05); f.push_back(go2Error ? 0x42 : 0x05); f.push_back(go2Error ? 0x90 : 0x10);
		word(0x11223344);					// made up
		word((uint32_t)((id & 0xFF) << 8) | (id >> 8));	// header ID, read as bytes 8..9 of the swapped frame
		word(0x0000000D);					// start block
		for (const Block& b : blocks()) {
			word(b.header);
			const uint16_t idx = (uint16_t)(b.header >> 16);
			std::vector<uint8_t> h;
			auto put32 = [&h](uint32_t v) { h.push_back((uint8_t)v); h.push_back((uint8_t)(v >> 8)); h.push_back((uint8_t)(v >> 16)); h.push_back((uint8_t)(v >> 24)); };
			auto put16 = [&h](uint16_t v) { h.push_back((uint8_t)v); h.push_back((uint8_t)(v >> 8)); };
			const uint32_t perZone = (b.header >> 4) & 0xFFF;	// entries listed
			if (idx == 0x54B4) {						// metadata: temperature at byte 8
				for (int k = 0; k < 12; ++k) h.push_back(k == 8 ? (uint8_t)siliconTemp : (uint8_t)(0xA0 + k));
			} else if (idx == 0x54C0) {
				put32(0x01020304);
			} else if (idx == 0x54D0) { for (uint32_t k = 0; k < perZone; ++k) put32(rawAmbient[k]); }
			else if (idx == 0x55D0) { for (uint32_t k = 0; k < perZone; ++k) put32(rawSpads[k]); }
			else if (idx == ix(0xDB84) || idx == 0x57D0) { for (uint32_t k = 0; k < perZone; ++k) h.push_back(nbTarget[k]); }
			else if (idx == ix(0xDBC4) || idx == 0x5890) { for (uint32_t k = 0; k < perZone; ++k) put32(rawSignal[k]); }
			else if (idx == ix(0xDEC4) || idx == 0x6490) { for (uint32_t k = 0; k < perZone; ++k) put16(rawSigma[k]); }
			else if (idx == ix(0xDF44) || idx == 0x6690) { for (uint32_t k = 0; k < perZone; ++k) put16((uint16_t)rawDistance[k]); }
			else if (idx == ix(0xE044) || idx == 0x6A90) { for (uint32_t k = 0; k < perZone; ++k) h.push_back(rawReflect[k]); }
			else if (idx == ix(0xE084) || idx == 0x6B90) { for (uint32_t k = 0; k < perZone; ++k) h.push_back(status[k]); }
			h.resize(b.bytes, 0);
			data(h);
		}
		word(0); word(0);
		const uint16_t fid = corruptNextFrame ? (uint16_t)(id ^ 0x0100) : id;
		corruptNextFrame = false;
		word((uint32_t)((fid & 0xFF) << 8) | (fid >> 8));
		if (!ranging) ++framesWhileStopped;
		memcpy(&page[2][0], f.data(), f.size() < 0x2C00 ? f.size() : 0x2C00);
		if (onInterrupt) onInterrupt();
	}
};

#endif
