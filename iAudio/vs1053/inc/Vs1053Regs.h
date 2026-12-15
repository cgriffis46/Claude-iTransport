/*
 * Vs1053Regs.h
 *
 *  The VLSI VS1053b's SCI registers, bits and the numbers the driver uses.
 *  From VLSI's VS1053b datasheet, version 1.20 (2012-12-03), the owner's
 *  copy; the section of each is given.
 */

#ifndef VS1053_REGS_H_
#define VS1053_REGS_H_

#include <stdint.h>

namespace vs10xx {

// SCI opcodes (7.4): instruction, address, a 16-bit word, MSb first.
constexpr uint8_t kSciWrite = 0x02;
constexpr uint8_t kSciRead  = 0x03;

// SCI registers (9.6).
enum Reg : uint8_t {
	SCI_MODE        = 0x0,
	SCI_STATUS      = 0x1,
	SCI_BASS        = 0x2,
	SCI_CLOCKF      = 0x3,
	SCI_DECODE_TIME = 0x4,
	SCI_AUDATA      = 0x5,
	SCI_WRAM        = 0x6,
	SCI_WRAMADDR    = 0x7,
	SCI_HDAT0       = 0x8,
	SCI_HDAT1       = 0x9,
	SCI_AIADDR      = 0xA,
	SCI_VOL         = 0xB,
	SCI_AICTRL0     = 0xC,
	SCI_AICTRL1     = 0xD,
	SCI_AICTRL2     = 0xE,
	SCI_AICTRL3     = 0xF,
};

// SCI_MODE bits (9.6.1). The firmware sets it to 0x4800 at start-up
// (SM_SDINEW and bit 14, SM_LINE1, the 9.6 table's footnote 6).
constexpr uint16_t SM_DIFF          = 1u << 0;
constexpr uint16_t SM_LAYER12       = 1u << 1;
constexpr uint16_t SM_RESET         = 1u << 2;
constexpr uint16_t SM_CANCEL        = 1u << 3;
constexpr uint16_t SM_EARSPEAKER_LO = 1u << 4;
constexpr uint16_t SM_TESTS         = 1u << 5;
constexpr uint16_t SM_STREAM        = 1u << 6;
constexpr uint16_t SM_EARSPEAKER_HI = 1u << 7;
constexpr uint16_t SM_DACT          = 1u << 8;
constexpr uint16_t SM_SDIORD        = 1u << 9;
constexpr uint16_t SM_SDISHARE      = 1u << 10;
constexpr uint16_t SM_SDINEW        = 1u << 11;
constexpr uint16_t SM_ADPCM         = 1u << 12;
constexpr uint16_t SM_LINE1         = 1u << 14;
constexpr uint16_t SM_CLK_RANGE     = 1u << 15;
constexpr uint16_t kModeAfterBoot   = 0x4800;

// SCI_STATUS (9.6.2): SS_VER in bits 7:4 is 4 for the VS1053 (and VS8053).
constexpr uint16_t SS_VER_MASK  = 0x00F0;
constexpr uint8_t  SS_VER_SHIFT = 4;
constexpr uint8_t  kVersionVs1053 = 4;
constexpr uint16_t SS_DO_NOT_JUMP = 1u << 15;

// SCI_CLOCKF (9.6.4): SC_MULT 15:13, SC_ADD 12:11, SC_FREQ 10:0 (0 means
// a 12.288 MHz XTALI, the Adafruit breakout's crystal).
// 0x8800 is 3.5x with 1.0x more allowed: 4.5 x 12.288 = 55.3 MHz, the
// highest CLKI allowed (4.2). The datasheet's 4.2 footnote recommends it;
// 10.2 says 0x9800 (3.5x + 1.5x = 61 MHz, over the 55.3 MHz maximum), and
// Adafruit's library writes 0x6000 (3.0x, no addition). 0x8800 is used.
constexpr uint16_t kClockfRecommended = 0x8800;

// SCI_VOL (9.6.11): attenuation in 0.5 dB steps, left in the high byte.
// 0xFEFE is silence; 0xFFFF powers the analog drivers down.
constexpr uint8_t  kVolSilent   = 0xFE;
constexpr uint16_t kVolPowerDown = 0xFFFF;

// HDAT1 values (9.6.9): what is being decoded.
constexpr uint16_t HDAT1_WAV  = 0x7665;  // "ve"
constexpr uint16_t HDAT1_ADTS = 0x4154;  // "AT", AAC ADTS
constexpr uint16_t HDAT1_ADIF = 0x4144;  // "AD", AAC ADIF
constexpr uint16_t HDAT1_M4A  = 0x4D34;  // "M4", AAC .mp4/.m4a
constexpr uint16_t HDAT1_WMA  = 0x574D;  // "WM"
constexpr uint16_t HDAT1_MIDI = 0x4D54;  // "MT"
constexpr uint16_t HDAT1_OGG  = 0x4F67;  // "Og"
// MP3/MP2/MP1: 0xFFE0..0xFFFF (the sync word in 15:5).

// Extra parameters in X memory (10.11), read through SCI_WRAMADDR/SCI_WRAM.
constexpr uint16_t kParamVersion     = 0x1E02;  // 3 on the VS1053b
constexpr uint16_t kParamPlaySpeed   = 0x1E04;
constexpr uint16_t kParamByteRate    = 0x1E05;
constexpr uint16_t kParamEndFillByte = 0x1E06;

// Ending a file (10.5.1) and cancelling one (10.5.2).
constexpr uint16_t kEndFillBytes    = 2052;  // endFillByte sent after a file, and after a cancel
constexpr uint16_t kCancelMaxBytes  = 2048;  // SM_CANCEL not cleared after this many: software reset
constexpr uint32_t kCancelMaxMs     = 1000;  // ... or after this long (10.5.2)

// SDI (7.2): with DREQ high the chip takes at least 32 bytes.
constexpr uint8_t  kSdiChunk = 32;

// SDI tests (10.12), with SM_TESTS set after a reset: 4 bytes then 4 zeros.
constexpr uint8_t kSineStart[4] = {0x53, 0xEF, 0x6E, 0x00};  // the 4th byte is n
constexpr uint8_t kTestExit[4]  = {0x45, 0x78, 0x69, 0x74};  // "Exit"

// The sine test's frequency (10.12.1): n's bits 7:5 index the sample
// rate, 4:0 are S; F = Fs * S / 128.
inline uint32_t sineTestHz(uint8_t n) {
	static const uint32_t fs[8] = {44100, 48000, 32000, 22050, 24000, 16000, 11025, 12000};
	return (uint32_t)(((uint64_t)fs[n >> 5] * (n & 0x1F) + 64u) / 128u);   // to the nearest Hz
}

// Timing (4.6, 9.6, 10.2, 10.3): XRESET low at least 2 XTALI cycles;
// DREQ rises at most 50000 XTALI cycles (4.1 ms at 12.288 MHz) after
// reset; the slowest register write (MODE with SM_RESET) holds DREQ low
// 22000 XTALI cycles (1.8 ms).
constexpr uint32_t kResetHoldMs = 2;    // rounded up a tick
constexpr uint32_t kBootMs      = 100;  // DREQ must have risen by then (far more than 4.1 ms)

} // namespace vs10xx

#endif /* VS1053_REGS_H_ */
