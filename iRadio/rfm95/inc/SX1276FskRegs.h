#pragma once
// Semtech SX1276/77/78/79 registers in FSK/OOK mode (HopeRF RFM95/96/97/98
// modules), the ones davis_sx1276 uses. LoRa mode's are in SX1276Regs.h:
// the two modes share the SPI address space but not the meaning of most
// addresses, so they are kept apart (namespace sx1276::fsk).
//
// Addresses and bits from Semtech's LoRaMac-node (src/radio/sx1276/
// sx1276Regs-Fsk.h, and sx1276.c for how they are used in RX). Semtech's
// datasheet could not be downloaded here. Where a meaning below comes
// from general knowledge rather than that header, it says so.
//
// Like the LoRa side, bit 7 of the address set means write
// (SPITransport::AddressBit::WriteHigh).

#include <stdint.h>

namespace sx1276 {
namespace fsk {

// ---- registers ----
const uint8_t kRegFifo           = 0x00;
const uint8_t kRegOpMode         = 0x01;
const uint8_t kRegBitrateMsb     = 0x02;   // then Lsb 0x03
const uint8_t kRegFdevMsb        = 0x04;   // then Lsb 0x05
const uint8_t kRegFrfMsb         = 0x06;   // then Mid 0x07, Lsb 0x08 (61.035 Hz steps, as the RFM69)
const uint8_t kRegPaConfig       = 0x09;
const uint8_t kRegPaRamp         = 0x0A;   // bits 6-5: FSK modulation shaping
const uint8_t kRegLna            = 0x0C;   // then RxConfig 0x0D, RssiConfig 0x0E
const uint8_t kRegRxConfig       = 0x0D;
const uint8_t kRegRssiConfig     = 0x0E;
const uint8_t kRegRssiThresh     = 0x10;   // -value / 2 dBm
const uint8_t kRegRssiValue      = 0x11;   // -value / 2 dBm, live while in RX
const uint8_t kRegRxBw           = 0x12;   // then AfcBw 0x13
const uint8_t kRegAfcBw          = 0x13;
const uint8_t kRegAfcFei         = 0x1A;
const uint8_t kRegAfcMsb         = 0x1B;   // then Lsb 0x1C: the AFC correction, signed, 61.035 Hz steps
const uint8_t kRegFeiMsb         = 0x1D;   // then Lsb 0x1E
const uint8_t kRegPreambleDetect = 0x1F;
const uint8_t kRegOsc            = 0x24;
const uint8_t kRegSyncConfig     = 0x27;   // then SyncValue1 0x28, SyncValue2 0x29
const uint8_t kRegSyncValue1     = 0x28;
const uint8_t kRegPacketConfig1  = 0x30;   // then PacketConfig2 0x31, PayloadLength 0x32
const uint8_t kRegPayloadLength  = 0x32;
const uint8_t kRegImageCal       = 0x3B;
const uint8_t kRegIrqFlags1      = 0x3E;   // then IrqFlags2 0x3F
const uint8_t kRegIrqFlags2      = 0x3F;
const uint8_t kRegDioMapping1    = 0x40;
const uint8_t kRegVersion        = 0x42;

const uint8_t kVersion = 0x12;   // RegVersion of the SX1276 family

// ---- RegOpMode ----
// Bit 7 LongRangeMode (0: FSK/OOK), only changed while in sleep; bits 6-5
// modulation type (00: FSK); bit 3 LowFrequencyModeOn, which must be 0 on
// the HF port (the 915/868 MHz bands) and is 1 after reset (RegOpMode
// resets to 0x09: general knowledge, not in LoRaMac-node's header);
// bits 2-0 the mode.
const uint8_t kOpLoRa      = 0x80;
const uint8_t kOpLowFreq   = 0x08;
const uint8_t kOpSleep     = 0x00;
const uint8_t kOpStandby   = 0x01;
const uint8_t kOpRx        = 0x05;
const uint8_t kOpModeMask  = 0x07;

// ---- RegPaRamp: modulation shaping 10 (Gaussian BT 0.5, general
// knowledge) with the reset 40 us PA ramp (0x09) ----
const uint8_t kPaRampGaussian05 = 0x40 | 0x09;

// ---- RegLna: gain G1 (the AGC sets it), LNA boost on the HF port ----
const uint8_t kLnaG1Boost = 0x23;

// ---- RegRxConfig ----
const uint8_t kRxRestartNoPllLock = 0x40;  // write only: restart the receiver
const uint8_t kRxAfcAuto     = 0x10;
const uint8_t kRxAgcAuto     = 0x08;
const uint8_t kRxTriggerPreamble = 0x06;   // AGC and AFC start on a detected preamble

// ---- RegRssiConfig: no offset, 8 sample smoothing (its reset value) ----
const uint8_t kRssiSmoothing8 = 0x02;

// ---- RegRxBw / RegAfcBw: mantissa (bits 4-3) and exponent (bits 2-0),
// BW = 32 MHz / (mant x 2^(exp + 2)) (general knowledge; the same as the
// RFM69's, without its DCC bits) ----
const uint8_t kBw25kHz  = 0x08 | 0x04;     // mant 20, exp 4
const uint8_t kBw50kHz  = 0x08 | 0x03;     // mant 20, exp 3
const uint8_t kBw100kHz = 0x08 | 0x02;     // mant 20, exp 2

// ---- RegAfcFei ----
const uint8_t kAfcAutoClear = 0x01;        // the AFC value is cleared at the start of each AFC

// ---- RegPreambleDetect: on, 2 bytes, 10 chips of error allowed ----
const uint8_t kPreambleDetect2Bytes = 0x80 | 0x20 | 0x0A;

// ---- RegOsc: ClkOut off ----
const uint8_t kOscClkOutOff = 0x07;

// ---- RegSyncConfig ----
// Bits 7-6 AutoRestartRxMode (01: on, without waiting for the PLL), bit 5
// preamble polarity (0: 0xAA), bit 4 sync on, bits 2-0 size - 1. There is
// no sync word error tolerance, unlike the RFM69's SyncTol.
const uint8_t kSyncAutoRestart = 0x40;
const uint8_t kSyncOn          = 0x10;
const uint8_t kSyncSize2       = 0x01;

// ---- RegPacketConfig1/2 ----
const uint8_t kPacket1FixedNoCrc = 0x00;   // fixed length, no DC free, no CRC, no address filter
const uint8_t kPacket2PacketMode = 0x40;   // packet mode, payload length bits 10-8 zero

// ---- RegImageCal ----
// Bit 6 starts an image (RX chain) calibration at the frequency set,
// bit 5 is set while it runs. 0x02 is the reset temperature threshold
// (10 degrees), temperature monitor on. LoRaMac-node calibrates in
// standby, FSK mode, at startup (RxChainCalibration).
const uint8_t kImageCalStart   = 0x40 | 0x02;
const uint8_t kImageCalRunning = 0x20;

// ---- RegIrqFlags1 / 2 ----
const uint8_t kIrq1ModeReady   = 0x80;
const uint8_t kIrq1SyncAddress = 0x01;
const uint8_t kIrq2FifoOverrun = 0x10;     // write 1: clears the FIFO
const uint8_t kIrq2PayloadReady = 0x04;

// ---- RegDioMapping1: DIO0 bits 7-6, DIO1 5-4, DIO2 3-2, DIO3 1-0 ----
// In packet mode RX: DIO0 00 PayloadReady, DIO2 11 SyncAddress (as
// LoRaMac-node maps them for FSK RX).
const uint8_t kDio0PayloadReadyDio2Sync = 0x00 | 0x0C;

} // namespace fsk
} // namespace sx1276
