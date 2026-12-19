#pragma once
// Checks, before the bench, that C++ exceptions work in this build: Coral
// compiles with -fno-exceptions and newlib-nano, and only ZXing and the bench
// are built with -fexceptions. ZXing-C++ 2.3 throws and catches as it decodes
// (QRDecoder.cpp catches BitSource's std::out_of_range and its FormatErrors);
// if unwinding didn't work, the first damaged QR code would end the program.
// The bench's own images may never take that path, so this takes it on purpose:
//   1. BitSource::readBits (compiled into libZXing) throws std::out_of_range
//      through ZXing's frames, caught here by type;
//   2. ZXing::ToDigit throws a ZXing::Error (a class not derived from
//      std::exception), caught by type with its Format kind intact.
// Needs ZXing's core/src on the include path.
#include <stdexcept>
#include "BitSource.h"
#include "ByteArray.h"
#include "Error.h"
#include "ZXAlgorithms.h"

inline int zxingExceptionChecksPassed() {
    int passed = 0;
    try {
        ZXing::ByteArray one(1);
        ZXing::BitSource bits(one);
        (void)bits.readBits(16);   // 16 bits from 8: throws
    } catch (const std::out_of_range&) {
        ++passed;
    } catch (...) {
    }
    try {
        (void)ZXing::ToDigit(12);   // not a digit: throws FormatError
    } catch (const ZXing::Error& e) {
        if (e.type() == ZXing::Error::Format) ++passed;
    } catch (...) {
    }
    return passed;   // 2 when both work
}
