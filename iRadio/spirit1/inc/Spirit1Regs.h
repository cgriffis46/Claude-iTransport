/*
 * Spirit1Regs.h
 *
 *  ST SPIRIT1 sub-GHz transceiver (the SPSGRF-868/915 modules, as on
 *  the B-L475E-IOT01A): register addresses, commands, states, and the
 *  arithmetic ST's library uses to turn Hz and dBm into register values.
 *
 *  Everything here is from ST's SPIRIT1 library as shipped in
 *  STM32CubeL4 (Projects/B-L475E-IOT01A/Applications/SubGhz/Common,
 *  spsgrf.h / spsgrf.c), not from the SPIRIT1 datasheet, which could not
 *  be downloaded here. Each function names the ST function it follows;
 *  spirit1_ref_test runs ST's own code against the same simulated chip
 *  and checks the registers come out the same.
 *
 *  SPI: every access is a two-byte header, then data, under one
 *  chip-select: 0x00 addr (write), 0x01 addr (read), 0x80 cmd (command);
 *  the linear FIFO is address 0xFF. The chip clocks out two status bytes
 *  during the header (MC_STATE1, MC_STATE0); this driver reads MC_STATE
 *  as registers instead (iBlockTransport throws the header's bytes away).
 *
 *  Only the high band (779-956 MHz) is supported: ST's PA curves for the
 *  others aren't carried over.
 */
#ifndef SPIRIT1REGS_H_
#define SPIRIT1REGS_H_
#include <stdint.h>

namespace spirit {

// SPI header bytes
static constexpr uint8_t kHdrWrite = 0x00;
static constexpr uint8_t kHdrRead = 0x01;
static constexpr uint8_t kHdrCommand = 0x80;
static constexpr uint8_t kLinearFifo = 0xFF;
static constexpr uint8_t kFifoSize = 96;

// Registers
static constexpr uint8_t kAnaFuncConf0 = 0x01;     // bit 6: 24/26 MHz RCO select
static constexpr uint8_t kGpio3Conf = 0x02;
static constexpr uint8_t kIfOffsetAna = 0x07;
static constexpr uint8_t kSynt3 = 0x08;             // SYNT3..0: WCP[7:5] | SYNT[25:21], ..., SYNT[4:0] | BS
static constexpr uint8_t kChSpace = 0x0C;           // CHSPACE, IF_OFFSET_DIG, FC_OFFSET1, FC_OFFSET0
static constexpr uint8_t kPaPower8 = 0x10;          // PA_POWER[8..1] at 0x10..0x17
static constexpr uint8_t kPaPower0 = 0x18;          // CWC[7:6], ramp, max index [2:0]
static constexpr uint8_t kMod1 = 0x1A;              // MOD1, MOD0, FDEV0, CHFLT
static constexpr uint8_t kMod0 = 0x1B;
static constexpr uint8_t kFdev0 = 0x1C;
static constexpr uint8_t kChflt = 0x1D;
static constexpr uint8_t kAfc2 = 0x1E;
static constexpr uint8_t kPcktCtrl4 = 0x30;         // PCKTCTRL4..1 at 0x30..0x33
static constexpr uint8_t kPcktLen1 = 0x34;
static constexpr uint8_t kSync4 = 0x36;             // SYNC4..1 at 0x36..0x39
static constexpr uint8_t kPcktFltOptions = 0x4F;
static constexpr uint8_t kProtocol2 = 0x50;
static constexpr uint8_t kProtocol1 = 0x51;
static constexpr uint8_t kChNum = 0x6C;
static constexpr uint8_t kRcoVcoCalibrIn1 = 0x6E;   // VCO word for TX [6:0]
static constexpr uint8_t kRcoVcoCalibrIn0 = 0x6F;   // VCO word for RX [6:0]
static constexpr uint8_t kIrqMask3 = 0x90;          // IRQ_MASK3..0 at 0x90..0x93 (0x93 bits 7:0)
static constexpr uint8_t kIqc = 0x99;               // IQC correction, 2 bytes (ST: 0x80 0xE3)
static constexpr uint8_t kSynthConfig1 = 0x9E;      // [7] reference divider, [2:1] VCO select
static constexpr uint8_t kSynthConfig0 = 0x9F;      // ST's "Vtune" workaround writes 0xA0
static constexpr uint8_t kVcoCurrent = 0xA1;        // ST's VCO calibration writes 0x25 (undocumented)
static constexpr uint8_t kDemConfig = 0xA3;         // bit 1 cleared: 2nd order DEM (ST)
static constexpr uint8_t kPmConfig1 = 0xA5;
static constexpr uint8_t kVcoBuffer = 0xA9;         // ST: 0x11 "enable VCO_L buffer" before TX
static constexpr uint8_t kXoRcoTest = 0xB4;         // bit 3 set: digital divider off
static constexpr uint8_t kReg0xBC = 0xBC;           // ST writes 0x22 (undocumented)
static constexpr uint8_t kMcState1 = 0xC0;          // MC_STATE1, MC_STATE0
static constexpr uint8_t kRcoVcoCalibrOut0 = 0xE5;  // VCO calibration result [6:0]
static constexpr uint8_t kLinearFifoStatus1 = 0xE6; // TX FIFO occupancy
static constexpr uint8_t kDeviceInfo1 = 0xF0;       // part number, version
static constexpr uint8_t kIrqStatus3 = 0xFA;        // IRQ_STATUS3..0 at 0xFA..0xFD, cleared by reading

// Bits
static constexpr uint8_t kIrq0TxDataSent = 0x04;    // in IRQ_MASK0 / IRQ_STATUS0
static constexpr uint8_t kIrq0TxFifoError = 0x20;   // TX FIFO underflow/overflow (ST: IRQ_MASK0 bit 5)
static constexpr uint8_t kProtocol2VcoCal = 0x02;
static constexpr uint8_t kAfc2FreezeOnSync = 0x80;
static constexpr uint8_t kProtocol1AutoPcktFlt = 0x01;
static constexpr uint8_t kFltSource = 0x10, kFltControl = 0x20, kFltCrc = 0x01;
static constexpr uint8_t kGpioDigOutLp = 0x02;      // with output 0x00 (nIRQ, active low)

// Commands
static constexpr uint8_t kCmdTx = 0x60, kCmdRx = 0x61, kCmdReady = 0x62, kCmdStandby = 0x63,
	kCmdSleep = 0x64, kCmdLockRx = 0x65, kCmdLockTx = 0x66, kCmdSabort = 0x67, kCmdSres = 0x70,
	kCmdFlushRxFifo = 0x71, kCmdFlushTxFifo = 0x72;

// Main controller states (MC_STATE0 >> 1)
static constexpr uint8_t kStateStandby = 0x40, kStateSleep = 0x36, kStateReady = 0x03, kStateLock = 0x0F,
	kStateRx = 0x33, kStateTx = 0x5F, kStateLockWon = 0x13;

// Modulation (MOD0 bits 6:4)
enum class Mod : uint8_t { Fsk = 0x00, GfskBt1 = 0x10, GfskBt05 = 0x50 };

static constexpr uint32_t kDoubleXtalThr = 30000000;   // above: the 48-52 MHz crystals, divided by 2
static constexpr uint32_t kHighBandMin = 778000000, kHighBandMax = 957100000;
static constexpr uint8_t kBandHalfFactor = 3;          // high band: B = 6
static constexpr uint8_t kBandSelect = 0x01;           // SYNT0_BS_6

inline bool highBand(uint32_t hz) { return hz >= kHighBandMin && hz <= kHighBandMax; }

// SpiritRadioSetFrequencyBase(): the synthesizer word, B/2 * 2^18 *
// refDiv / fXO * f, cut to a whole number (ST in double: the same for
// any frequency whose product isn't within a rounding of a whole one;
// spirit1_ref_test compares).
inline uint32_t synthWord(uint32_t hz, uint32_t xtalHz, bool refDiv) {
	const uint64_t num = (uint64_t)hz * kBandHalfFactor * (262144u * (refDiv ? 2u : 1u));
	return (uint32_t)(num / xtalHz);
}
// SpiritRadioGetFrequencyBase(): back from the word, rounded.
inline uint32_t synthHz(uint32_t word, uint32_t xtalHz, bool refDiv) {
	const uint64_t den = (uint64_t)262144u * (refDiv ? 2u : 1u) * kBandHalfFactor;
	return (uint32_t)(((uint64_t)word * xtalHz + den / 2) / den);
}

// SpiritRadioSearchWCP(): the VCO charge pump word for a channel.
inline uint8_t searchWcp(uint32_t fcHz) {
	static const uint16_t kVco[16] = { 4644, 4708, 4772, 4836, 4902, 4966, 5030, 5095,
	                                   5161, 5232, 5303, 5375, 5448, 5519, 5592, 5663 };
	const uint32_t vco = fcHz / 1000u * (2u * kBandHalfFactor);
	int i;
	if (vco >= (uint32_t)kVco[15] * 1000u) {
		i = 15;
	} else {
		for (i = 0; i < 15 && vco > (uint32_t)kVco[i] * 1000u; ++i) {}
		if (i != 0) --i;
	}
	return (uint8_t)(i % 8);
}
// SYNT3..SYNT0
inline void synthRegs(uint32_t word, uint8_t wcp, uint8_t out[4]) {
	out[0] = (uint8_t)(((word >> 21) & 0x1F) | (uint8_t)(wcp << 5));
	out[1] = (uint8_t)(word >> 13);
	out[2] = (uint8_t)(word >> 5);
	out[3] = (uint8_t)(((word & 0x1F) << 3) | kBandSelect);
}
// SpiritCalibrationSelectVco() as SpiritRadioSetFrequencyBase() picks it.
inline bool vcoHigh(uint32_t fcHz) { return fcHz >= 860166667u; }

// SpiritRadioSearchDatarateME(), with the digital divider on (fXO > 30 MHz) or off.
inline void datarateME(uint32_t bps, uint32_t xtalHz, bool digDiv, uint8_t* m, uint8_t* e) {
	const uint8_t div = digDiv ? 1 : 0;
	int i = 15;
	while (i >= 0 && !(bps >= (xtalHz >> (20 - i + div)))) --i;
	if (i < 0) i = 0;
	*e = (uint8_t)i;
	const uint8_t mt = (uint8_t)((bps * ((uint32_t)1 << (23 - i))) / (xtalHz >> (5 + div)) - 256u);   // 32 bits, as ST
	uint16_t best = 0xFFFF;
	for (int j = 0; j < 3; ++j) {
		int16_t d;
		const uint8_t cand = (uint8_t)(mt + j - 1);
		if (mt + j - 1) {
			d = (int16_t)(bps - (((256u + (uint8_t)(mt + j - 1)) * (xtalHz >> (5 + div))) >> (23 - i)));
		} else {
			d = 0x7FFF;
		}
		const uint16_t a = (uint16_t)(d > 0 ? d : -d);
		if (a < best) { best = a; *m = cand; }
	}
}
inline uint32_t datarateBps(uint8_t m, uint8_t e, uint32_t xtalHz, bool digDiv) {
	return ((xtalHz >> (5 + (digDiv ? 1 : 0))) * (256u + m)) >> (23 - e);
}

// SpiritRadioSearchFreqDevME(), in single precision as ST does.
inline void fdevME(uint32_t hz, uint32_t xtalHz, uint8_t* m, uint8_t* e) {
	const float step = (float)xtalHz / (float)(1u << 18);
	uint8_t i;
	uint32_t a, bp = 0, b = 0;
	for (i = 0; i < 10; ++i) {
		a = (uint32_t)(step * (uint32_t)(7.5 * (1 << i)));
		if (hz < a) break;
	}
	*e = i;
	for (i = 0; i < 8; ++i) {
		bp = b;
		b = (uint32_t)(step * (uint32_t)((8.0 + i) / 2 * (1 << *e)));
		if (hz < b) break;
	}
	*m = i;
	if ((hz - bp) < (b - hz)) --*m;
}
inline uint32_t fdevHz(uint8_t m, uint8_t e, uint32_t xtalHz) {
	return (uint32_t)((float)xtalHz / (float)(1u << 18) * (uint32_t)((8.0 + m) / 2 * (1 << e)));
}

// SpiritRadioSearchChannelBwME(): ST's channel filter table (for a 26 MHz
// clock, in 100 Hz), scaled to fXO (halved with the digital divider).
inline void chfltME(uint32_t hz, uint32_t xtalHz, bool digDiv, uint8_t* m, uint8_t* e) {
	static const uint16_t kBw[90] = {
		8001, 7951, 7684, 7368, 7051, 6709, 6423, 5867, 5414, 4509, 4259, 4032, 3808, 3621, 3417, 3254, 2945, 2703,
		2247, 2124, 2011, 1900, 1807, 1706, 1624, 1471, 1350, 1123, 1062, 1005,  950,  903,  853,  812,  735,  675,
		 561,  530,  502,  474,  451,  426,  406,  367,  337,  280,  265,  251,  237,  226,  213,  203,  184,  169,
		 140,  133,  126,  119,  113,  106,  101,   92,   84,   70,   66,   63,   59,   56,   53,   51,   46,   42,
		  35,   33,   31,   30,   28,   27,   25,   23,   21,   18,   17,   16,   15,   14,   13,   13,   12,   11 };
	const uint32_t f = (xtalHz / (digDiv ? 2u : 1u)) / 100u;
	int i;
	for (i = 0; i < 90 && hz < (uint32_t)((kBw[i] * f) / 2600u); ++i) {}
	if (i != 0) {
		const int it = i;
		uint16_t best = 0xFFFF;
		for (int j = 0; j < 3; ++j) {
			const int k = it + j - 1;
			if (k < 0 || k > 89) continue;   // ST reads one past the table at i = 90; never for a sane bandwidth
			const int16_t d = (int16_t)(hz - (uint32_t)((kBw[k] * f) / 2600u));
			const uint16_t a = (uint16_t)(d > 0 ? d : -d);
			if (a < best) { best = a; i = k; }
		}
	}
	*e = (uint8_t)(i / 9);
	*m = (uint8_t)(i % 9);
}

// SpiritRadioInit()'s IF offsets: ROUND(3 * 480140 / (fXO >> 12) - 64),
// the digital one with fXO >> 13 when the divider is on.
inline uint8_t stRound(float a) { return (uint8_t)(((a - (uint32_t)a) > 0.5f) ? (uint32_t)a + 1 : (uint32_t)a); }
inline uint8_t ifOffsetAna(uint32_t xtalHz) { return stRound((3.0f * 480140) / (xtalHz >> 12) - 64); }
inline uint8_t ifOffsetDig(uint32_t xtalHz) {
	return xtalHz < kDoubleXtalThr ? ifOffsetAna(xtalHz) : stRound((3.0f * 480140) / (xtalHz >> 13) - 64);
}
// SpiritRadioInit()'s channel space factor.
inline uint8_t chSpaceFactor(uint32_t spaceHz, uint32_t xtalHz) {
	return (uint8_t)(((uint32_t)spaceHz << 9) / (xtalHz >> 6) + 1);
}

// SpiritRadioGetdBm2Reg() for the high band: ST's curves measured on its
// boards, 915 MHz above 900 MHz, 868 below. 1..90, lower is more power.
inline uint8_t paDbmToReg(uint32_t fBaseHz, float dbm) {
	static const float k[2][6] = {
		{-2.11f, 25.66f, -2.11f, 25.66f, -2.00f, 31.28f},   // 915
		{-2.04f, 23.45f, -2.04f, 23.45f, -1.95f, 27.66f},   // 868
	};
	const int i = fBaseHz < 900000000u ? 1 : 0;
	int j = 1;
	if (dbm > 0 && 13.0f / k[i][2] - k[i][3] / k[i][2] < dbm) j = 0;
	else if (dbm <= 0 && 40.0f / k[i][2] - k[i][3] / k[i][2] > dbm) j = 2;
	float r = k[i][2 * j] * dbm + k[i][2 * j + 1];
	if (r < 1) r = 1;
	else if (r > 90) r = 90;
	return (uint8_t)r;
}

// The board's SDN pin (high: shut down), for spirit1. The driver holds
// a pointer, which must outlive it.
class iPins {
public:
	virtual ~iPins() {}
	virtual void shutdown(bool on) = 0;
};

} // namespace spirit

#endif /* SPIRIT1REGS_H_ */
