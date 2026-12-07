/*
 * lps22hb_ref_test.cpp
 *
 * Is lps35hw<TTransport> also an LPS22HB driver? The B-L475E-IOT01A carries
 * an LPS22HB (I2C2, address 0x5D), and ST describes the LPS35HW as the same
 * sensor in a water-resistant package. Checked here against ST's own LPS22HB
 * driver, lps22hb-pid (BSD-3, github.com/STMicroelectronics/lps22hb-pid),
 * run on the same simulated chip as ours:
 *
 *  - every register address the driver uses, and WHO_AM_I's value, equal
 *    ST's LPS22HB defines;
 *  - our driver configures the chip for 2000 random parameter sets, and ST's
 *    getters read back each setting it meant (data rate, low-pass filter,
 *    BDU, auto-increment, I2C left on, the interrupt pin's sources, polarity
 *    and drive, the FIFO's mode and watermark);
 *  - our software reset and one-shot trigger are the bytes ST's reset_set()
 *    and one_shoot_trigger_set() write to the same register;
 *  - 3000 random readings: our pressure and temperature are bit for bit ST's
 *    lps22hb_from_lsb_to_hpa(pressure_raw_get()) and
 *    lps22hb_from_lsb_to_degc(temperature_raw_get()); and the conversion
 *    alone over every one of the 2^24 pressure codes.
 *
 * Built by CMake with -DLPS22HB_REF_DIR=<clone of lps22hb-pid>, or:
 *   g++ -std=c++17 -I../inc -I<itransport>/inc -I<isensor>/inc -I<ref>
 *       lps22hb_ref_test.cpp <ref>/lps22hb_reg.c <itransport>/src/BusTransport.cpp -o lps22hb_ref_test
 */

#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include "lps35hw.h"
extern "C" {
#include "lps22hb_reg.h"
}

using namespace LPS35HW;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// The chip: a register file with the LPS22HB's self-clearing bits (made up
// timing: boot 3 ms after a reset, a one-shot conversion 40 ms).
struct Chip {
	uint8_t reg[256] = {0};
	uint32_t now = 0;
	uint32_t bootUntil = 0, convEnd = 0;
	uint8_t lastResetWrite = 0, lastOneShotWrite = 0;

	Chip() { powerOn(); }
	void powerOn() {
		std::memset(reg, 0, sizeof reg);
		reg[0x0F] = 0xB1;
		reg[0x11] = 0x10;	// IF_ADD_INC set at reset
	}
	void write(uint8_t r, uint8_t v) {
		if (r == 0x11) {
			if (v & 0x04) { lastResetWrite = v; powerOn(); bootUntil = now + 3; return; }
			if (v & 0x01) { lastOneShotWrite = v; convEnd = now + 40; }
			reg[r] = v & ~0x05;
			return;
		}
		reg[r] = v;
	}
	uint8_t read(uint8_t r) const {
		if (r == 0x25) return static_cast<int32_t>(now - bootUntil) < 0 ? 0x80 : 0x00;
		if (r == 0x11) return reg[r] | (static_cast<int32_t>(now - convEnd) < 0 ? 0x01 : 0x00);
		return reg[r];
	}
};

// Our driver's bus: each transfer lands on the next poll.
class Bus : public ISensorTransport {
public:
	explicit Bus(Chip& c) : chip_(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* b, uint8_t n) override {
		if (busy_) return false;
		for (uint8_t i = 0; i < n; ++i) chip_.write(static_cast<uint8_t>(r + i), b[i]);
		busy_ = true; read_ = false;
		return true;
	}
	bool readRegs(uint8_t r, uint8_t* b, uint8_t n) override {
		if (busy_) return false;
		busy_ = true; read_ = true; r_ = r; dst_ = b; n_ = n;
		return true;
	}
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override {
		if (!busy_) return false;
		if (read_) for (uint8_t i = 0; i < n_; ++i) dst_[i] = chip_.read(static_cast<uint8_t>(r_ + i));
		busy_ = false;
		return false;
	}
	bool lastOpFailed() const override { return false; }
	bool checkDevice() override { return true; }

private:
	Chip& chip_;
	mutable bool busy_ = false;
	bool read_ = false;
	uint8_t r_ = 0, n_ = 0;
	uint8_t* dst_ = nullptr;
};

// ST's driver on the same chip.
static int32_t stRead(void* h, uint8_t r, uint8_t* b, uint16_t n) {
	for (uint16_t i = 0; i < n; ++i) b[i] = static_cast<Chip*>(h)->read(static_cast<uint8_t>(r + i));
	return 0;
}
static int32_t stWrite(void* h, uint8_t r, const uint8_t* b, uint16_t n) {
	for (uint16_t i = 0; i < n; ++i) static_cast<Chip*>(h)->write(static_cast<uint8_t>(r + i), b[i]);
	return 0;
}
static stmdev_ctx_t ctxFor(Chip& c) {
	stmdev_ctx_t x = {};
	x.write_reg = stWrite;
	x.read_reg = stRead;
	x.handle = &c;
	return x;
}

template <typename TSensor>
static int runFor(TSensor& s, Chip& c, uint32_t ms, float* t, float* p) {
	int n = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		++c.now;
		s.main(c.now);
		if (s.newData()) { s.tempPressure(t, p); ++n; }
	}
	return n;
}

static void registerMap() {
	std::printf("the register map\n");
	const struct { int ours, st; const char* name; } regs[] = {
		{interrupt_cfg_addr, LPS22HB_INTERRUPT_CFG, "INTERRUPT_CFG"}, {ths_p_l_addr, LPS22HB_THS_P_L, "THS_P_L"},
		{ths_p_h_addr, LPS22HB_THS_P_H, "THS_P_H"}, {who_am_i_addr, LPS22HB_WHO_AM_I, "WHO_AM_I"},
		{ctrl_reg1_addr, LPS22HB_CTRL_REG1, "CTRL_REG1"}, {ctrl_reg2_addr, LPS22HB_CTRL_REG2, "CTRL_REG2"},
		{ctrl_reg3_addr, LPS22HB_CTRL_REG3, "CTRL_REG3"}, {fifo_ctrl_addr, LPS22HB_FIFO_CTRL, "FIFO_CTRL"},
		{ref_p_xl_addr, LPS22HB_REF_P_XL, "REF_P_XL"}, {ref_p_l_addr, LPS22HB_REF_P_L, "REF_P_L"},
		{ref_p_h_addr, LPS22HB_REF_P_H, "REF_P_H"}, {rpds_l_addr, LPS22HB_RPDS_L, "RPDS_L"},
		{rpds_h_addr, LPS22HB_RPDS_H, "RPDS_H"}, {res_conf_addr, LPS22HB_RES_CONF, "RES_CONF"},
		{int_source_addr, LPS22HB_INT_SOURCE, "INT_SOURCE"}, {fifo_status_addr, LPS22HB_FIFO_STATUS, "FIFO_STATUS"},
		{status_addr, LPS22HB_STATUS, "STATUS"}, {press_out_xl_addr, LPS22HB_PRESS_OUT_XL, "PRESS_OUT_XL"},
		{press_out_l_addr, LPS22HB_PRESS_OUT_L, "PRESS_OUT_L"}, {press_out_h_addr, LPS22HB_PRESS_OUT_H, "PRESS_OUT_H"},
		{temp_out_l_addr, LPS22HB_TEMP_OUT_L, "TEMP_OUT_L"}, {temp_out_h_addr, LPS22HB_TEMP_OUT_H, "TEMP_OUT_H"},
		{lpfp_res_addr, LPS22HB_LPFP_RES, "LPFP_RES"},
	};
	bool all = true;
	for (const auto& r : regs) {
		if (r.ours != r.st) { std::printf("        %s: ours 0x%02X, ST's 0x%02X\n", r.name, r.ours, r.st); all = false; }
	}
	check(all, "all 23 register addresses equal ST's LPS22HB defines");
	check(LPS35HW_WHO_AM_I == LPS22HB_ID, "WHO_AM_I 0xB1 = LPS22HB_ID");
	check(LPS35HW_ADDR == (LPS22HB_I2C_ADD_H >> 1), "address 0x5D = LPS22HB_I2C_ADD_H (0xBB) >> 1, SA0 high");
	const int odrs[][2] = {{lps35hw_odr_0hz, LPS22HB_POWER_DOWN}, {lps35hw_odr_1hz, LPS22HB_ODR_1_Hz},
	                       {lps35hw_odr_10hz, LPS22HB_ODR_10_Hz}, {lps35hw_odr_25hz, LPS22HB_ODR_25_Hz},
	                       {lps35hw_odr_50hz, LPS22HB_ODR_50_Hz}, {lps35hw_odr_75hz, LPS22HB_ODR_75_Hz}};
	bool odrOk = true;
	for (const auto& o : odrs) odrOk = odrOk && o[0] == o[1];
	check(odrOk, "the data rate codes equal ST's (one-shot = power down, 1..75 Hz)");
	const int modes[][2] = {{fifo_bypass_mode, LPS22HB_BYPASS_MODE}, {fifo_mode, LPS22HB_FIFO_MODE},
	                        {stream_mode, LPS22HB_STREAM_MODE}, {stream_to_fifo_mode, LPS22HB_STREAM_TO_FIFO_MODE},
	                        {bypass_to_stream_mode, LPS22HB_BYPASS_TO_STREAM_MODE},
	                        {dynamic_stream_mode, LPS22HB_DYNAMIC_STREAM_MODE}, {bypass_to_fifo_mode, LPS22HB_BYPASS_TO_FIFO_MODE}};
	bool modeOk = true;
	for (const auto& m : modes) modeOk = modeOk && m[0] == m[1];
	check(modeOk, "the FIFO mode codes equal ST's");
}

static void configurations() {
	std::printf("2000 random configurations, read back by ST's getters\n");
	std::mt19937 rng(22);
	const lps35hw_odr_t odrs[] = {lps35hw_odr_0hz, lps35hw_odr_1hz, lps35hw_odr_10hz, lps35hw_odr_25hz,
	                              lps35hw_odr_50hz, lps35hw_odr_75hz};
	const fifo_mode_t modes[] = {fifo_bypass_mode, fifo_mode, stream_mode, stream_to_fifo_mode,
	                             bypass_to_stream_mode, dynamic_stream_mode, bypass_to_fifo_mode};
	int bad = 0, resetBad = 0, oneShotBad = 0, started = 0;
	for (int i = 0; i < 2000; ++i) {
		lps35hw_param_t p = {};
		p.odr = lps35hw_odr_0hz;   // one-shot: the driver's measurements below need it
		if (rng() % 4 == 0) p.odr = odrs[rng() % 6];
		p.en_lpfp = rng() & 1;
		p.lpfp_cfg = p.en_lpfp && (rng() & 1);   // ST has no code for "off" with cfg set
		p.int_h_l = rng() & 1; p.pp_od = rng() & 1; p.f_fss5 = rng() & 1; p.f_fth = rng() & 1;
		p.f_ovr = rng() & 1; p.drdy = rng() & 1; p.int_s2 = rng() & 1; p.int_s1 = rng() & 1;
		p.fifo_mode = modes[rng() % 7];
		p.fifo_threshold = static_cast<uint8_t>(rng() % 32);
		Chip chip;
		lps35hw<Bus> s(p, chip);
		float t = NAN, pr = NAN;
		runFor(s, chip, 1500, &t, &pr);
		started += !std::isnan(pr);

		stmdev_ctx_t x = ctxFor(chip);
		lps22hb_odr_t odr; uint8_t bdu, inc, drdy, ovr, fth, full; lps22hb_lpfp_t lpf; lps22hb_i2c_dis_t i2c;
		lps22hb_int_s_t ints; lps22hb_int_h_l_t pol; lps22hb_pp_od_t ppod; lps22hb_f_mode_t fm; uint8_t wtm, id;
		lps22hb_data_rate_get(&x, &odr); lps22hb_block_data_update_get(&x, &bdu);
		lps22hb_auto_add_inc_get(&x, &inc); lps22hb_low_pass_filter_mode_get(&x, &lpf);
		lps22hb_i2c_interface_get(&x, &i2c); lps22hb_int_pin_mode_get(&x, &ints);
		lps22hb_int_polarity_get(&x, &pol); lps22hb_pin_mode_get(&x, &ppod);
		lps22hb_drdy_on_int_get(&x, &drdy); lps22hb_fifo_ovr_on_int_get(&x, &ovr);
		lps22hb_fifo_threshold_on_int_get(&x, &fth); lps22hb_fifo_full_on_int_get(&x, &full);
		lps22hb_fifo_mode_get(&x, &fm); lps22hb_fifo_watermark_get(&x, &wtm); lps22hb_device_id_get(&x, &id);
		const lps22hb_lpfp_t wantLpf = !p.en_lpfp ? LPS22HB_LPF_ODR_DIV_2 : p.lpfp_cfg ? LPS22HB_LPF_ODR_DIV_20 : LPS22HB_LPF_ODR_DIV_9;
		const int wantInts = (p.int_s2 ? 2 : 0) | (p.int_s1 ? 1 : 0);
		const bool ok = id == LPS22HB_ID && odr == static_cast<int>(p.odr) && bdu == 1 && inc == 1 && lpf == wantLpf &&
		                i2c == LPS22HB_I2C_ENABLE && ints == wantInts && pol == (p.int_h_l ? LPS22HB_ACTIVE_LOW : LPS22HB_ACTIVE_HIGH) &&
		                ppod == (p.pp_od ? LPS22HB_OPEN_DRAIN : LPS22HB_PUSH_PULL) && drdy == p.drdy && ovr == p.f_ovr &&
		                fth == p.f_fth && full == p.f_fss5 && fm == static_cast<int>(p.fifo_mode) && wtm == p.fifo_threshold;
		if (!ok && bad++ < 3) std::printf("        set %d: odr %d/%d lpf %d/%d ints %d/%d fm %d/%d wtm %u/%u\n", i, odr, p.odr,
		                                  lpf, wantLpf, ints, wantInts, fm, p.fifo_mode, wtm, p.fifo_threshold);

		// ST's reset and one-shot from the same register state as ours.
		Chip st;
		stmdev_ctx_t y = ctxFor(st);
		lps22hb_reset_set(&y, 1);
		if (st.lastResetWrite != chip.lastResetWrite) ++resetBad;
		if (p.odr == lps35hw_odr_0hz) {
			std::memcpy(st.reg, chip.reg, sizeof st.reg);
			st.now = chip.now + 100;
			lps22hb_one_shoot_trigger_set(&y, 1);
			if (st.lastOneShotWrite != chip.lastOneShotWrite) ++oneShotBad;
		}
	}
	check(bad == 0, "each setting read back by ST's getters as meant (data rate, filter, BDU, auto-increment, I2C on, "
	                "interrupt sources, polarity and drive, FIFO mode and watermark)");
	check(resetBad == 0, "the software reset: the byte ST's lps22hb_reset_set() writes (0x14)");
	check(oneShotBad == 0, "the one-shot trigger: the byte ST's lps22hb_one_shoot_trigger_set() writes");
	check(started == 2000, "every configuration measured");
}

static void readings() {
	std::printf("3000 random readings against ST's conversions\n");
	std::mt19937 rng(35);
	Chip chip;
	lps35hw_param_t p = {};
	p.odr = lps35hw_odr_0hz;
	lps35hw<Bus> s(p, chip);
	float t = NAN, pr = NAN;
	runFor(s, chip, 1500, &t, &pr);
	stmdev_ctx_t x = ctxFor(chip);
	int bad = 0, got = 0;
	for (int i = 0; i < 3000; ++i) {
		const uint32_t raw = rng() & 0xFFFFFF;
		const uint16_t traw = static_cast<uint16_t>(rng());
		chip.reg[0x28] = raw & 0xFF; chip.reg[0x29] = (raw >> 8) & 0xFF; chip.reg[0x2A] = (raw >> 16) & 0xFF;
		chip.reg[0x2B] = traw & 0xFF; chip.reg[0x2C] = traw >> 8;
		s.startMeasurement();
		if (runFor(s, chip, 1200, &t, &pr) == 0) { ++bad; continue; }
		++got;
		uint32_t stP; int16_t stT;
		lps22hb_pressure_raw_get(&x, &stP);
		lps22hb_temperature_raw_get(&x, &stT);
		const float wantP = lps22hb_from_lsb_to_hpa(static_cast<int32_t>(stP));
		const float wantT = lps22hb_from_lsb_to_degc(stT);
		if (std::memcmp(&wantP, &pr, 4) != 0 || std::memcmp(&wantT, &t, 4) != 0) {
			if (bad++ < 3) std::printf("        raw %06X %04X: ours %.6f hPa %.2f C, ST's %.6f %.2f\n", raw, traw, pr, t, wantP, wantT);
		}
	}
	if (got != 3000) std::printf("        %d readings, %d failed\n", got, bad);
	check(got == 3000 && bad == 0, "3000 readings: pressure (hPa) and temperature (C) bit for bit ST's");

	// The conversion alone, every pressure code: ours sign-extends 24 bits and
	// divides by 4096; ST's shifts up 8 bits and divides by 1048576.
	int diff = 0;
	for (uint32_t raw = 0; raw < (1u << 24); ++raw) {
		int32_t ours = static_cast<int32_t>(raw);
		if (ours & 0x800000) ours -= 0x1000000;
		const float a = static_cast<float>(ours) / 4096.0f;
		const float b = lps22hb_from_lsb_to_hpa(static_cast<int32_t>(raw << 8));
		if (std::memcmp(&a, &b, 4) != 0) ++diff;
	}
	check(diff == 0, "the pressure conversion over all 2^24 codes: identical");
}

int main() {
	registerMap();
	configurations();
	readings();
	std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "passed", g_failures, g_failures == 1 ? "" : "s");
	return g_failures ? 1 : 0;
}
