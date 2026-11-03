#pragma once
// The Modbus RTU register map of the RS485 wind vane board (an AS5600 and
// an STM32G031 in Claude-WX's vane), shared unchanged by the board's own
// firmware (the slave, not written yet) and Rs485WindVane (the master's
// side). Raise kMapVersion on any incompatible change.
//
// Bus defaults: address 1, 19200 baud, 8N1.
// The board reports the MECHANICAL magnet angle; the north offset and the
// direction sense are applied on the host (WindVaneBase::Calibration), so
// a board can be swapped without re-flashing it.
//
// AS5600 register meanings (RAW ANGLE, AGC, MAGNITUDE, MD/ML/MH) are
// general knowledge of ams' datasheet, not checked here.
#include <stdint.h>

namespace wvreg {

constexpr uint16_t kMapVersion = 1;
constexpr uint8_t kDefaultAddress = 1;

// ---- input registers (function 0x04), read as one block of kInputCount ----
enum InputReg : uint16_t {
    Status = 0,           // StatusBit flags
    RawAngle = 1,         // 0..4095, the AS5600's RAW ANGLE (4096 = 360 deg)
    Agc = 2,              // the AS5600's AGC (0..255 at 5 V, 0..128 at 3.3 V)
    Magnitude = 3,        // the AS5600's MAGNITUDE (CORDIC magnitude)
    SampleCounter = 4,    // +1 per new AS5600 read, wraps; frozen means stale
    FirmwareVersion = 5,  // high byte kMapVersion, low byte the firmware build
    kInputCount = 6
};

enum StatusBit : uint16_t {
    MagnetDetected = 1u << 0,   // AS5600 MD
    MagnetTooWeak = 1u << 1,    // AS5600 ML (AGC at its maximum)
    MagnetTooStrong = 1u << 2,  // AS5600 MH (AGC at its minimum)
    SensorI2cFault = 1u << 3,   // the board's MCU can't talk to the AS5600
};

// ---- holding registers (functions 0x03 / 0x06) ----
enum HoldingReg : uint16_t {
    SlaveAddress = 0,    // 1..247, applied by Commit
    BaudCode = 1,        // BaudCodes, applied by Commit
    SamplePeriodMs = 2,  // the board's AS5600 read period, 5..1000
    Commit = 3,          // write kCommitKey: save to flash and apply
    kHoldingCount = 4
};

enum BaudCodes : uint16_t { Baud9600 = 0, Baud19200 = 1, Baud38400 = 2, Baud115200 = 3 };
constexpr uint16_t kCommitKey = 0xA55A;

}  // namespace wvreg
