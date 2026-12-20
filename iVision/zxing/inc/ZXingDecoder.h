#pragma once
#include <cstddef>
#include "iBarcodeDecoder.h"

namespace vision {

// iBarcodeDecoder on ZXing-C++ 2.3 (Apache-2.0, built from ZXING_DIR):
// ReadBarcodes() on the grey image, on the CPU. ZXing allocates as it
// works (std::vector, std::string): this is Linux code.
//
// The settings are ZXing's ReaderOptions. tryHarder, tryRotate and
// tryDownscale on cost time but find codes that are small, turned or in a
// big image; minLineCount is how many scan lines must agree on a 1D code
// before it counts (ZXing's default 2; more is fewer misreads on a
// damaged label, at the cost of reads).
class ZXingDecoder : public iBarcodeDecoder {
public:
    struct Config {
        FormatSet formats = kLinearFormats | kQrFormats;
        bool      tryHarder = true;
        bool      tryRotate = true;
        bool      tryInvert = false;   // light bars on a dark ground too
        bool      tryDownscale = true;
        uint8_t   minLineCount = 2;
        // ITF (interleaved 2 of 5) can be read in part: a scan line across
        // a turned code gave "0001234567" for "00012345678905" in the
        // decoder test. So an ITF read must have this many digits (0: any)
        // and, with itfCheckDigit, a right GS1 mod-10 check digit (ITF-14
        // and most other uses carry one). Reads that fail are dropped
        // (rejected()).
        uint8_t   itfLength = 14;
        bool      itfCheckDigit = true;
        // The text as ZXing's HRI ("Human Readable Interpretation", its
        // default: GS1 codes as "(01)..."), or plain (the bytes as encoded,
        // FNC1 as the GS character 0x1D).
        bool      plainText = false;
    };

    ZXingDecoder() : ZXingDecoder(Config()) {}
    explicit ZXingDecoder(const Config& cfg) : cfg_(cfg) {}

    size_t decode(const GrayImage& img, BarcodeRead* out, size_t max) override;

    const Config& config() const { return cfg_; }
    uint32_t      rejected() const { return rejected_; }

    // The GS1 mod-10 check (the last digit checks the others: weights 3
    // and 1 from the right). false for anything but 2 or more digits.
    static bool gs1CheckDigitOk(const char* digits, size_t n);

    // Our format bits <-> ZXing's BarcodeFormat flags (as an int).
    static int           toZXing(FormatSet set);
    static BarcodeFormat fromZXing(int zxingFormat);

private:
    Config   cfg_;
    uint32_t rejected_ = 0;
};

}  // namespace vision
