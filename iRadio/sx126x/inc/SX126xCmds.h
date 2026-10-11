#pragma once
// Semtech SX1261/SX1262/SX1268 (and the STM32WL's radio, the same core):
// opcodes, IRQ bits, registers and the arithmetic of the LoRa settings.
// Pure logic, header-only.
//
// Not from Semtech's datasheet (it could not be downloaded here): the
// numbers are from Semtech's own driver, LoRaMac-node v4.7.0
// (src/radio/sx126x/sx126x.h, sx126x.c, radio.c), and agree with RadioLib
// (src/modules/SX126x, what MeshCore runs on) wherever both have them.
// Where the two differ it says so below.
//
// The SX126x is driven by commands, not registers: an opcode and its
// parameters under one chip-select, most significant byte first. A read
// command answers with a status byte after the opcode (and after the
// address of a register or buffer read), then its data. The BUSY pin must
// be low before chip-select falls.

#include <stdint.h>
#include "LoRaPhy.h"

namespace sx126 {

// ---- opcodes (LoRaMac-node RadioCommands_t) ----
static constexpr uint8_t kCmdGetStatus           = 0xC0;
static constexpr uint8_t kCmdWriteRegister       = 0x0D;
static constexpr uint8_t kCmdReadRegister        = 0x1D;
static constexpr uint8_t kCmdWriteBuffer         = 0x0E;
static constexpr uint8_t kCmdReadBuffer          = 0x1E;
static constexpr uint8_t kCmdSetSleep            = 0x84;
static constexpr uint8_t kCmdSetStandby          = 0x80;
static constexpr uint8_t kCmdSetTx               = 0x83;
static constexpr uint8_t kCmdSetRx               = 0x82;
static constexpr uint8_t kCmdSetPacketType       = 0x8A;
static constexpr uint8_t kCmdSetRfFrequency      = 0x86;
static constexpr uint8_t kCmdSetTxParams         = 0x8E;
static constexpr uint8_t kCmdSetPaConfig         = 0x95;
static constexpr uint8_t kCmdSetBufferBaseAddr   = 0x8F;
static constexpr uint8_t kCmdSetModulationParams = 0x8B;
static constexpr uint8_t kCmdSetPacketParams     = 0x8C;
static constexpr uint8_t kCmdGetRxBufferStatus   = 0x13;
static constexpr uint8_t kCmdGetPacketStatus     = 0x14;
static constexpr uint8_t kCmdSetDioIrqParams     = 0x08;
static constexpr uint8_t kCmdGetIrqStatus        = 0x12;
static constexpr uint8_t kCmdClearIrqStatus      = 0x02;
static constexpr uint8_t kCmdCalibrate           = 0x89;
static constexpr uint8_t kCmdCalibrateImage      = 0x98;
static constexpr uint8_t kCmdSetRegulatorMode    = 0x96;
static constexpr uint8_t kCmdGetDeviceErrors     = 0x17;
static constexpr uint8_t kCmdClearDeviceErrors   = 0x07;
static constexpr uint8_t kCmdSetDio3AsTcxoCtrl   = 0x97;
static constexpr uint8_t kCmdSetDio2AsRfSwitch   = 0x9D;
static constexpr uint8_t kCmdSetFallbackMode     = 0x93;
static constexpr uint8_t kCmdStopTimerOnPreamble = 0x9F;
static constexpr uint8_t kCmdSetLoRaSymbTimeout  = 0xA0;
static constexpr uint8_t kNop                    = 0x00;

// ---- parameters ----
static constexpr uint8_t kStandbyRc       = 0x00;
static constexpr uint8_t kPacketTypeLoRa  = 0x01;
static constexpr uint8_t kRegulatorLdo    = 0x00;
static constexpr uint8_t kRegulatorDcdc   = 0x01;
static constexpr uint8_t kCalibrateAll    = 0x7F;
static constexpr uint8_t kSleepCold       = 0x00;   // config lost; 0x04 would be a warm start
static constexpr uint8_t kFallbackStdbyRc = 0x20;   // after TX/RX: STDBY_RC (RadioLib)
static constexpr uint8_t kHeaderExplicit  = 0x00;
static constexpr uint8_t kRamp200us       = 0x04;
// SetPaConfig for the SX1262 and SX1268's high power PA, up to +22 dBm:
// paDutyCycle 4, hpMax 7, deviceSel 0, paLut 1 (LoRaMac-node's
// SX126xSetTxParams; RadioLib uses a table of lower settings below 22 dBm
// for efficiency, with the same power out).
static constexpr uint8_t kPaDutyCycle = 0x04, kPaHpMax = 0x07, kPaDeviceSel1262 = 0x00, kPaLut = 0x01;
// SetRx/SetTx timeouts are in 15.625 us steps (64 a ms).
static constexpr uint32_t kRxContinuous = 0xFFFFFF;
static constexpr uint32_t kRxSingleTimer = 0xFFFFu << 6;   // ~65 s, as LoRaMac-node; the symbol timeout ends it sooner
static constexpr uint32_t kTimerStepsPerMs = 64;

// TCXO supply voltages on DIO3 (SetDio3AsTcxoCtrl).
enum class Tcxo : uint8_t { V1_6 = 0, V1_7 = 1, V1_8 = 2, V2_2 = 3, V2_4 = 4, V2_7 = 5, V3_0 = 6, V3_3 = 7, None = 0xFF };

// ---- IRQ bits (LoRaMac-node RadioIrqMasks_t) ----
static constexpr uint16_t kIrqTxDone         = 0x0001;
static constexpr uint16_t kIrqRxDone         = 0x0002;
static constexpr uint16_t kIrqPreamble       = 0x0004;
static constexpr uint16_t kIrqSyncWordValid  = 0x0008;
static constexpr uint16_t kIrqHeaderValid    = 0x0010;
static constexpr uint16_t kIrqHeaderError    = 0x0020;
static constexpr uint16_t kIrqCrcError       = 0x0040;
static constexpr uint16_t kIrqTimeout        = 0x0200;
static constexpr uint16_t kIrqAll            = 0xFFFF;

// The status byte: chip mode in bits 6:4, command status in bits 3:1.
static constexpr uint8_t kModeStbyRc   = 0x2;
static constexpr uint8_t kModeStbyXosc = 0x3;
static constexpr uint8_t kModeFs       = 0x4;
static constexpr uint8_t kModeRx       = 0x5;
static constexpr uint8_t kModeTx       = 0x6;
inline uint8_t chipMode(uint8_t status) { return (uint8_t)((status >> 4) & 0x07); }
inline uint8_t commandStatus(uint8_t status) { return (uint8_t)((status >> 1) & 0x07); }

// GetDeviceErrors, the low byte.
static constexpr uint16_t kErrXoscStart = 0x0020;   // the oscillator did not start (a TCXO not powered)

// ---- registers ----
static constexpr uint16_t kRegVersionString = 0x0320;   // "SX1261 ..." on SX1261 and SX1262, "SX1268" (RadioLib)
static constexpr uint16_t kRegSyncTimeout   = 0x0706;   // written with SetLoRaSymbNumTimeout (LoRaMac-node)
static constexpr uint16_t kRegIqPolarity    = 0x0736;   // bit 2: datasheet 15.4 workaround
static constexpr uint16_t kRegSyncWord      = 0x0740;   // and 0x0741
static constexpr uint16_t kRegTxModulation  = 0x0889;   // bit 2: datasheet 15.1 workaround (500 kHz)
static constexpr uint16_t kRegRxGain        = 0x08AC;
static constexpr uint16_t kRegTxClamp       = 0x08D8;   // bits 4:1: datasheet 15.2 workaround (SX1262/8)
static constexpr uint16_t kRegOcp           = 0x08E7;   // 2.5 mA steps
static constexpr uint8_t  kRxGainPowerSaving = 0x94;
static constexpr uint8_t  kRxGainBoosted     = 0x96;    // ~2 mA more for ~3 dB of sensitivity
static constexpr uint8_t  kIqPolarityBit     = 0x04;
static constexpr uint8_t  kTxModulationBit   = 0x04;
static constexpr uint8_t  kTxClampBits       = 0x1E;

// ---- arithmetic ----

// The SX1276's one byte sync word as the SX126x's two: 0x12 (private,
// MeshCore) is 0x1424 and 0x34 (public LoRaWAN) is 0x3444. Each nibble
// goes to the top of a byte, with 4 below (RadioLib's control bits 0x44;
// LoRaMac-node writes the same two values as constants). An SX1276 with
// sync word s talks to an SX126x with these.
inline uint8_t syncWordMsb(uint8_t s) { return (uint8_t)((s & 0xF0) | 0x04); }
inline uint8_t syncWordLsb(uint8_t s) { return (uint8_t)(((s & 0x0F) << 4) | 0x04); }

// SetRfFrequency's value: f * 2^25 / 32 MHz, rounded to the nearest step
// (0.95 Hz), as LoRaMac-node's SX126xConvertFreqInHzToPllStep.
inline uint32_t pllSteps(uint32_t freqHz) { return (uint32_t)((((uint64_t)freqHz << 25) + 16000000u) / 32000000u); }
inline uint32_t freqFromPllSteps(uint32_t steps) { return (uint32_t)(((uint64_t)steps * 32000000u + (1u << 24)) >> 25); }

// SetModulationParams' bandwidth codes, by lora::Bw (the SX1276's codes,
// 7.8 kHz .. 500 kHz): LoRaMac-node's RadioLoRaBandwidths_t.
inline uint8_t bandwidthCode(lora::Bw bw) {
	static const uint8_t code[10] = {0x00, 0x08, 0x01, 0x09, 0x02, 0x0A, 0x03, 0x04, 0x05, 0x06};
	const uint8_t i = (uint8_t)bw;
	return i < 10 ? code[i] : 0x04;
}
// The other way, for the simulator. 0xFF: no such code.
inline uint8_t bwFromCode(uint8_t code) {
	static const uint8_t bw[11] = {0, 2, 4, 6, 7, 8, 9, 0xFF, 1, 3, 5};
	return code < 11 ? bw[code] : 0xFF;
}

// CalibrateImage for the band holding f: LoRaMac-node's table. Below
// 425 MHz, RadioLib's rule for a band 8 MHz wide around f
// (calibrateImageRejection: (f - 5) / 4 rounded down to odd, (f + 5) / 4
// rounded up to odd), which LoRaMac-node has no answer for.
inline void imageCalibration(uint32_t freqHz, uint8_t out[2]) {
	if (freqHz > 900000000u)      { out[0] = 0xE1; out[1] = 0xE9; }
	else if (freqHz > 850000000u) { out[0] = 0xD7; out[1] = 0xDB; }
	else if (freqHz > 770000000u) { out[0] = 0xC1; out[1] = 0xC5; }
	else if (freqHz > 460000000u) { out[0] = 0x75; out[1] = 0x81; }
	else if (freqHz > 425000000u) { out[0] = 0x6B; out[1] = 0x6F; }
	else {
		const uint32_t mhz = freqHz / 1000000u;
		uint32_t lo = mhz > 5 ? (mhz - 5) / 4 : 0;
		uint32_t hi = (mhz + 5 + 3) / 4;
		if ((lo & 1) == 0) lo = lo ? lo - 1 : 1;
		if ((hi & 1) == 0) ++hi;
		out[0] = (uint8_t)lo; out[1] = (uint8_t)hi;
	}
}

// SetLoRaSymbNumTimeout's mantissa and exponent, and the register
// LoRaMac-node writes with it (SX126xSetLoRaSymbNumTimeout): the timeout
// is mant * 2^(2 * exp + 1) symbols, so it rounds up a little.
struct SymbTimeout { uint8_t cmd; uint8_t reg; };
inline SymbTimeout symbTimeout(uint16_t symbols) {
	uint16_t mant = (uint16_t)(((symbols > 248 ? 248 : symbols) + 1) >> 1);
	uint8_t exp = 0;
	while (mant > 31) { mant = (uint16_t)((mant + 3) >> 2); ++exp; }
	SymbTimeout t;
	t.cmd = (uint8_t)(mant << (2 * exp + 1));
	t.reg = (uint8_t)(exp + (mant << 3));
	return t;
}
inline uint16_t symbolsFromTimeoutCmd(uint8_t cmd) {   // for the simulator: what the chip makes of it
	// cmd = mant << (2 exp + 1), mant <= 31: the timeout is cmd symbols.
	return cmd;
}

// GetPacketStatus: RSSI = -raw / 2 dBm, SNR = raw / 4 dB (signed, rounded).
inline int16_t packetRssiDbm(uint8_t raw) { return (int16_t)(-(int16_t)raw / 2); }
inline int8_t packetSnrDb(uint8_t raw) { return (int8_t)(((int8_t)raw + 2) >> 2); }

} // namespace sx126
