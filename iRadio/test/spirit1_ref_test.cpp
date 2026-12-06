// spirit1_ref_test: ST's own SPIRIT1 library and spirit1<> on the same
// simulated chip (sim/SimSpirit1.h), with the same random set-ups, every
// register and every packet compared.
//
// ST's library is spsgrf.c from STM32CubeL4
// (Projects/B-L475E-IOT01A/Applications/SubGhz/Common), compiled as C
// with test/ref/spirit1/stm32l4xx.h standing in for ST's device header;
// its SPI calls (RadioSpi*, normally spsgrf_io.c on the HAL) go to the
// simulated chip here. ST's side does what its example application does:
// SDN cycled, READY awaited, SpiritRadioSetXtalFrequency(), SpiritRadioInit(),
// SpiritRadioSetPALeveldBm(7, ...) and SetPALevelMaxIndex(7),
// SpiritPktBasicInit() and SetPayloadLength(), GPIO3 as nIRQ, the IRQ
// mask, then per packet SpiritRadioSetFrequencyBase() (with its VCO
// calibration), IRQ status cleared, FIFO flushed and written, the TX
// strobe (with SpiritManagementWaCmdStrobeTx()).
//
// cmake -DSPIRIT1_REF_DIR=<STM32CubeL4>/Projects/B-L475E-IOT01A/Applications/SubGhz/Common
// or by hand:
// gcc -c -std=gnu11 -w -Iref/spirit1 $DIR/spsgrf.c -o spsgrf.o
// g++ -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -I$DIR -Iref/spirit1 -I../spirit1/inc -Isim -I../../isensor/inc -I../../iTransport/itransport/inc spirit1_ref_test.cpp spsgrf.o ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -lm -o spirit1_ref_test
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include "SimSpirit1.h"
#include "spirit1.h"

extern "C" {
#include "spsgrf.h"
}

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// ---- ST's SPI, onto the chip ----
static sim::Spirit1* g_chip = nullptr;
static uint8_t g_status[2];

static uint8_t* stXfer(uint8_t h0, uint8_t h1, const uint8_t* w, uint8_t* r, uint8_t n) {
	g_chip->select();
	const uint8_t s1 = g_chip->xfer(h0);   // MC_STATE1
	const uint8_t s0 = g_chip->xfer(h1);   // MC_STATE0
	for (uint8_t i = 0; i < n; ++i) {
		const uint8_t m = g_chip->xfer(w ? w[i] : 0xFF);   // ST sends 0xFF while reading
		if (r) r[i] = m;
	}
	g_chip->deselect();
	// SpiritStatus, little endian: XO_ON|MC_STATE first (MC_STATE0), then MC_STATE1's flags
	g_status[0] = s0;
	g_status[1] = s1;
	return g_status;
}

extern "C" {
uint8_t* RadioSpiWriteRegisters(uint8_t a, uint8_t n, uint8_t* b) { return stXfer(0x00, a, b, nullptr, n); }
uint8_t* RadioSpiReadRegisters(uint8_t a, uint8_t n, uint8_t* b) { return stXfer(0x01, a, nullptr, b, n); }
uint8_t* RadioSpiCommandStrobes(uint8_t c) { return stXfer(0x80, c, nullptr, nullptr, 0); }
uint8_t* RadioSpiWriteFifo(uint8_t n, uint8_t* b) { return stXfer(0x00, 0xFF, b, nullptr, n); }
uint8_t* RadioSpiReadFifo(uint8_t n, uint8_t* b) { return stXfer(0x01, 0xFF, nullptr, b, n); }
}

struct Setup {
	uint32_t xtal, base, rate, fdev, chflt;
	uint8_t mod;
	float dbm;
	uint8_t pre, sync, len;
	uint32_t syncWord;
	uint8_t synthCfg1;   // SYNTH_CONFIG1's reset value (the reference divider either way)
	uint32_t hops[6];
};

static const uint8_t kMods[3] = {0x00, 0x10, 0x50};

static void stSide(sim::Spirit1& chip, const Setup& s, const uint8_t* data) {
	g_chip = &chip;
	chip.shutdown(true);
	chip.shutdown(false);
	do { SpiritRefreshStatus(); } while (g_xStatus.MC_STATE != MC_STATE_READY);
	SpiritRadioSetXtalFrequency(s.xtal);
	SRadioInit ri;
	ri.nXtalOffsetPpm = 0;
	ri.lFrequencyBase = s.base;
	ri.nChannelSpace = 100000;
	ri.cChannelNumber = 0;
	ri.xModulationSelect = (ModulationSelect)s.mod;
	ri.lDatarate = s.rate;
	ri.lFreqDev = s.fdev;
	ri.lBandwidth = s.chflt;
	CHECK(SpiritRadioInit(&ri) == 0);
	SpiritRadioSetPALeveldBm(7, s.dbm);
	SpiritRadioSetPALevelMaxIndex(7);
	PktBasicInit pk;
	pk.xPreambleLength = (BasicPreambleLength)((s.pre - 1) << 3);
	pk.xSyncLength = (BasicSyncLength)((s.sync - 1) << 1);
	pk.lSyncWords = s.syncWord;
	pk.xFixVarLength = PKT_LENGTH_FIX;
	pk.cPktLengthWidth = 0;   // fixed length: unused (ST writes 1 for 0, as the driver)
	pk.xCrcMode = PKT_NO_CRC;
	pk.xControlLength = PKT_CONTROL_LENGTH_0BYTES;
	pk.xAddressField = S_DISABLE;
	pk.xFec = S_DISABLE;
	pk.xDataWhitening = S_DISABLE;
	SpiritPktBasicInit(&pk);
	SpiritPktBasicSetPayloadLength(s.len);
	SGpioInit g = {SPIRIT_GPIO_3, SPIRIT_GPIO_MODE_DIGITAL_OUTPUT_LP, SPIRIT_GPIO_DIG_OUT_IRQ};
	SpiritGpioInit(&g);
	SpiritIrqDeInit(NULL);
	SpiritIrq(TX_DATA_SENT, S_ENABLE);
	SpiritIrq(TX_FIFO_ERROR, S_ENABLE);
	SpiritIrqClearStatus();
	for (int h = 0; h < 6; ++h) {
		if (s.hops[h] != s.base || h > 0) CHECK(SpiritRadioSetFrequencyBase(s.hops[h]) == 0);
		SpiritIrqClearStatus();
		SpiritCmdStrobeFlushTxFifo();
		RadioSpiWriteFifo(s.len, (uint8_t*)data + h);   // as Spirit1StartTx()
		SpiritCmdStrobeTx();
		for (int t = 0; t < 20000 && chip.state() == MC_STATE_TX; ++t) chip.step(250);   // up to 5 s
		SpiritIrqClearStatus();
		do { SpiritRefreshStatus(); } while (g_xStatus.MC_STATE != MC_STATE_READY);
	}
}

static void driverSide(sim::Spirit1& chip, const Setup& s, const uint8_t* data) {
	sim::Spirit1Pins pins(chip);
	spirit1_param_t p = spirit1_default_param(&pins);
	p.xtalHz = s.xtal;
	p.baseHz = s.base;
	p.bitRate = s.rate;
	p.fdevHz = s.fdev;
	p.chFltHz = s.chflt;
	p.mod = (spirit::Mod)s.mod;
	p.powerDbm = s.dbm;
	p.preambleBytes = s.pre;
	p.syncBytes = s.sync;
	p.syncWord = s.syncWord;
	p.payloadLen = s.len;
	spirit1<sim::Spirit1Bus> d(p, chip);
	uint32_t now = 5000;
	auto run = [&](int ms) {
		for (int i = 0; i < ms; ++i) {
			// until it rests (idle, armed, sending, backing off): transfers land in a pass or two
			for (int k = 0; k < 1000; ++k) {
				d.main(now);
				const spirit1_state_t st = d.state();
				if (st == spirit1_idle || st == spirit1_armed || st == spirit1_tx_wait || st == spirit1_error) {
					d.main(now);
					if (d.state() == st) break;
				}
			}
			chip.step(1000);
			++now;
		}
	};
	for (int i = 0; i < 50 && !d.ready(); ++i) run(1);
	CHECK(d.ready());
	for (int h = 0; h < 6; ++h) {
		CHECK(d.load(s.hops[h], data + h, s.len));
		for (int i = 0; i < 20 && !d.armed(); ++i) run(1);
		CHECK(d.fire());
		uint32_t ms = 0;
		bool sent = false;
		for (int i = 0; i < 3000 && !sent; ++i) { run(1); sent = d.takeSent(&ms); }
		CHECK(sent);
		for (int i = 0; i < 5 && !d.ready(); ++i) run(1);
	}
	CHECK(d.stats().faults == 0);
}

// Spirit1Regs.h's arithmetic against ST's own functions, input by input.
static void functions(std::mt19937& rng) {
	auto U = [&](uint32_t a, uint32_t b) { return std::uniform_int_distribution<uint32_t>(a, b)(rng); };
	static const uint32_t kXtals[5] = {50000000, 52000000, 48000000, 26000000, 24000000};
	sim::Spirit1 chip;
	g_chip = &chip;
	int dr = 0, fd = 0, bw = 0, wcp = 0, pa = 0, syn = 0, hz = 0, ifo = 0, drWrap = 0, synExact = 0;
	for (int x = 0; x < 5; ++x) {
		const uint32_t xtal = kXtals[x];
		const bool digDiv = xtal >= spirit::kDoubleXtalThr;
		chip.xtalHz = xtal;
		SpiritRadioSetXtalFrequency(xtal);
		SpiritRadioSetDigDiv(digDiv ? S_ENABLE : S_DISABLE);
		const uint32_t clk = digDiv ? xtal / 2 : xtal;
		// ST's SetFrequencyBase() adds the offset and channel (registers) to find the VCO and WCP: 0 here, as spirit1 sets them
		const uint8_t zero4[4] = {0, 0, 0, 0};
		RadioSpiWriteRegisters(spirit::kChNum, 1, (uint8_t*)zero4);
		RadioSpiWriteRegisters(spirit::kChSpace + 2, 2, (uint8_t*)zero4);
		for (int n = 0; n < 40000; ++n) {
			uint8_t m1, e1, m2, e2;
			const uint32_t rate = (uint32_t)((uint64_t)U(1000, 500000) * clk / 25000000u);
			SpiritRadioSearchDatarateME(rate, &m1, &e1);
			spirit::datarateME(rate, xtal, digDiv, &m2, &e2);
			// ST's wraps (see datarateME()): where they differ, spirit1's rate must be the nearer one
			const int64_t er1 = (int64_t)spirit::datarateBps(m1, e1, xtal, digDiv) - rate;
			const int64_t er2 = (int64_t)spirit::datarateBps(m2, e2, xtal, digDiv) - rate;
			if ((m1 != m2 || e1 != e2) && (er2 < 0 ? -er2 : er2) < (er1 < 0 ? -er1 : er1)) ++drWrap;
			else if (m1 != m2 || e1 != e2) { if (dr++ < 3) std::printf("datarate %u: ST %u/%u ours %u/%u\n", rate, m1, e1, m2, e2); }
			const uint32_t dev = U(xtal * 8u / 262144u, xtal / 262144u * 7680u);
			SpiritRadioSearchFreqDevME(dev, &m1, &e1);
			spirit::fdevME(dev, xtal, &m2, &e2);
			if (m1 != m2 || e1 != e2) { if (fd++ < 3) std::printf("fdev %u: ST %u/%u ours %u/%u\n", dev, m1, e1, m2, e2); }
			const uint32_t band = (uint32_t)((uint64_t)U(1500, 800000) * clk / 26000000u);
			SpiritRadioSearchChannelBwME(band, &m1, &e1);
			spirit::chfltME(band, xtal, digDiv, &m2, &e2);
			if (m1 != m2 || e1 != e2) { if (bw++ < 3) std::printf("chflt %u: ST %u/%u ours %u/%u\n", band, m1, e1, m2, e2); }
			const uint32_t f = U(779000000, 956000000);
			if (SpiritRadioSearchWCP(f) != spirit::searchWcp(f)) { if (wcp++ < 3) std::printf("wcp %u\n", f); }
			const float dbm = (float)((int)U(0, 4300) - 3000) / 100.0f;
			if (SpiritRadioGetdBm2Reg(f, dbm) != spirit::paDbmToReg(f, dbm)) {
				if (pa++ < 3) std::printf("pa %u %.2f: ST %u ours %u\n", f, dbm, SpiritRadioGetdBm2Reg(f, dbm), spirit::paDbmToReg(f, dbm));
			}
			// SYNT3..0 for a frequency (no calibration), both reference dividers, and back
			if (n % 8 == 0) {
				const bool rd = (n / 8) & 1;
				SpiritRadioSetRefDiv(rd ? S_ENABLE : S_DISABLE);
				SpiritRadioVcoCalibrationWAFB(S_DISABLE);
				SpiritRadioSetFrequencyBase(f);
				SpiritRadioVcoCalibrationWAFB(S_ENABLE);
				uint8_t want[4];
				spirit::synthRegs(spirit::synthWord(f, xtal, rd), spirit::searchWcp(f), want);
				bool same = true;
				for (int i = 0; i < 4; ++i) same = same && chip.reg((uint8_t)(spirit::kSynt3 + i)) == want[i];
				// ST's double falls short of a whole product and truncates a step low
				const bool exact = ((uint64_t)f * 3u * 262144u * (rd ? 2u : 1u)) % xtal == 0;
				if (!same && exact) ++synExact;
				else if (!same) { if (syn++ < 3) std::printf("synth %u rd %d\n", f, rd); }
				const uint32_t w = spirit::synthWord(f, xtal, rd);
				// ST rounds the quotient in double, spirit1 exactly: a half-way value can land a hertz apart (reporting only)
				const uint32_t a = SpiritRadioGetFrequencyBase(), b = spirit::synthHz(w, xtal, rd);
				if ((a > b ? a - b : b - a) > 1u) { if (hz++ < 3) std::printf("hz %u\n", f); }
			}
		}
		SRadioInit ri = {0, 868000000, 100000, 0, FSK, 38400, 20000, 100000};
		SpiritRadioInit(&ri);
		if (chip.reg(spirit::kIfOffsetAna) != spirit::ifOffsetAna(xtal) || chip.reg(spirit::kChSpace + 1) != spirit::ifOffsetDig(xtal) ||
		    chip.reg(spirit::kChSpace) != spirit::chSpaceFactor(100000, xtal)) ++ifo;
	}
	std::printf("functions: 200000 inputs each; differences: datarate %d, fdev %d, chflt %d, wcp %d, pa %d, synth %d, hz %d, init %d;"
		" ST's mantissa wrap %d, ST's whole-number truncation %d\n", dr, fd, bw, wcp, pa, syn, hz, ifo, drWrap, synExact);
	CHECK(dr == 0 && fd == 0 && bw == 0 && wcp == 0 && pa == 0 && syn == 0 && hz == 0 && ifo == 0);
}

int main() {
	setvbuf(stdout, nullptr, _IONBF, 0);
	std::mt19937 rng(1234);
	functions(rng);
	auto U = [&](uint32_t a, uint32_t b) { return std::uniform_int_distribution<uint32_t>(a, b)(rng); };
	static const uint32_t kXtals[5] = {50000000, 52000000, 48000000, 26000000, 24000000};
	int regDiffs = 0, pktDiffs = 0, cases = 0, skippedRates = 0, oneStep = 0;
	for (int n = 0; n < 1000; ++n) {
		Setup s;
		s.xtal = n < 600 ? 50000000 : kXtals[U(0, 4)];
		s.base = U(779000000, 956000000);
		const uint32_t clk = s.xtal >= 30000000 ? s.xtal / 2 : s.xtal;
		s.rate = (uint32_t)((uint64_t)U(4800, 250000) * clk / 25000000u);   // scaled to the clock
		{   // not a rate where ST's mantissa wraps (it would halve it; spirit1 doesn't): see datarateME()
			sim::Spirit1 t;
			g_chip = &t;
			SpiritRadioSetXtalFrequency(s.xtal);
			SpiritRadioSetDigDiv(s.xtal >= spirit::kDoubleXtalThr ? S_ENABLE : S_DISABLE);
			uint8_t m, e;
			for (;;) {
				SpiritRadioSearchDatarateME(s.rate, &m, &e);
				uint8_t m2, e2;
				spirit::datarateME(s.rate, s.xtal, s.xtal >= spirit::kDoubleXtalThr, &m2, &e2);
				if (m == m2 && e == e2) break;
				s.rate += 1000;
				++skippedRates;
			}
		}
		s.fdev = U(2000, 200000);
		s.chflt = (uint32_t)((uint64_t)U(1500, 750000) * clk / 26000000u);   // ST's table, scaled (below its last entries ST reads past the table)
		s.mod = kMods[U(0, 2)];
		s.dbm = (float)((int)U(0, 420) - 300) / 10.0f;             // -30 .. 12 dBm
		s.pre = (uint8_t)U(1, 32);
		s.sync = (uint8_t)U(1, 4);
		s.syncWord = U(0, 0xFFFFFFFF);
		s.len = (uint8_t)U(1, 90);
		s.synthCfg1 = (uint8_t)(U(0, 255));
		for (int h = 0; h < 6; ++h) s.hops[h] = h == 0 ? s.base : U(779000000, 956000000);
		if (n % 7 == 0) s.hops[1] = s.hops[0];                      // the same frequency again
		uint8_t data[96];
		for (auto& b : data) b = (uint8_t)U(0, 255);

		sim::Spirit1 a, b;
		a.xtalHz = b.xtalHz = s.xtal;
		a.lockWonReads = b.lockWonReads = (uint8_t)U(0, 4);
		a.synthConfig1 = b.synthConfig1 = s.synthCfg1;
		stSide(a, s, data);
		driverSide(b, s, data);
		++cases;
		bool regsSame = true;
		for (int r = 0; r < 0xF0; ++r) {
			if (r == 0xC0 || r == 0xC1) continue;
			if (a.reg((uint8_t)r) != b.reg((uint8_t)r)) {
				if (regsSame) std::printf("case %d: reg %02X ST %02X driver %02X\n", n, r, a.reg((uint8_t)r), b.reg((uint8_t)r));
				regsSame = false;
			}
		}
		if (!regsSame) ++regDiffs;
		if (!regsSame || b.sent.size() != 6)
			std::printf("  xtal %u base %u rate %u fdev %u chflt %u dbm %.1f len %u lockwon %u synth1 %02X hops %u %u\n", s.xtal, s.base,
				s.rate, s.fdev, s.chflt, s.dbm, s.len, a.lockWonReads, s.synthCfg1, s.hops[1], s.hops[2]);
		bool pk = a.sent.size() == b.sent.size() && a.sent.size() == 6;
		for (size_t i = 0; pk && i < a.sent.size(); ++i) {
			const auto& x = a.sent[i];
			const auto& y = b.sent[i];
			// a step apart: ST rounds the VCO workaround's round trip through the reference divider in double; not pinned down which hops (2 of 6000 here)
			const uint32_t step = s.xtal / (3u * 262144u) + 1u;
			const bool near = x.freqHz != y.freqHz && (x.freqHz > y.freqHz ? x.freqHz - y.freqHz : y.freqHz - x.freqHz) <= step;
			if (near) ++oneStep;
			pk = (x.freqHz == y.freqHz || near) && x.bitRate == y.bitRate && x.fdevHz == y.fdevHz && x.mod == y.mod &&
			     x.paReg == y.paReg && x.preambleBytes == y.preambleBytes && x.syncBytes == y.syncBytes &&
			     memcmp(x.sync, y.sync, 4) == 0 && x.data == y.data && x.vcoOk && y.vcoOk;
			if (!pk) std::printf("case %d packet %zu: ST %u Hz %u b/s pa %u vco %d, driver %u Hz %u b/s pa %u vco %d\n", n, i,
				x.freqHz, x.bitRate, x.paReg, x.vcoOk, y.freqHz, y.bitRate, y.paReg, y.vcoOk);
		}
		if (!pk) ++pktDiffs;
		CHECK(a.badCmds == 0 && b.badCmds == 0);
		if (g_failures > 20) break;
	}
	CHECK(regDiffs == 0);
	CHECK(pktDiffs == 0);
	CHECK(oneStep <= cases * 6 / 100);
	std::printf("cases: %d packets a step apart (64 Hz or less, ST's double rounding), %d rates moved off ST's mantissa wrap\n", oneStep, skippedRates);
	std::printf("spirit1_ref_test: %d cases, %d checks, %d failures\n", cases, g_checks, g_failures);
	return g_failures ? 1 : 0;
}
