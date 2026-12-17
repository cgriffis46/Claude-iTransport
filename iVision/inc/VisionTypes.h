#pragma once
#include <cstddef>
#include <cstdint>

// The value types the vision node passes between its parts: a grey
// image (a view of someone else's pixels), a barcode format, and one
// decoded barcode. Plain data, no allocation, C++14.
namespace vision {

// 8-bit luminance, row by row. A view: the pixels belong to whoever made
// it (a camera's buffer, a FrameSlot, a test) and are valid only for the
// call they are passed to.
struct GrayImage {
    const uint8_t* data = nullptr;
    uint16_t       width = 0;
    uint16_t       height = 0;
    uint32_t       stride = 0;   // bytes from one row to the next (>= width)

    bool valid() const { return data != nullptr && width > 0 && height > 0 && stride >= width; }
};

// What a decoder can report. The 1D formats and QR (the owner's choice
// for phase 0, 2026-12-17); the rest are listed so a decoder that finds
// one can say so.
enum class BarcodeFormat : uint8_t {
    None = 0,
    Code128,
    Code39,
    Code93,
    Codabar,
    EAN8,
    EAN13,
    UPCA,
    UPCE,
    ITF,
    DataBar,
    DataBarExpanded,
    DataBarLimited,
    QRCode,
    MicroQRCode,
    Other,
};

// A set of formats, one bit each (1u << format).
typedef uint32_t FormatSet;
constexpr FormatSet formatBit(BarcodeFormat f) { return 1u << static_cast<uint8_t>(f); }

// The 1D formats the node reads by default ("1d"). GS1 DataBar is left
// out: ZXing-C++ 2.3's DataBar reader read codes out of pure noise in the
// decoder test (112 false reads in 50 empty frames with tryHarder on, 1
// with it off; none from the formats here). Ask for "databar" only if the
// labels carry it, and then expect misreads.
constexpr FormatSet kLinearFormats =
    formatBit(BarcodeFormat::Code128) | formatBit(BarcodeFormat::Code39) | formatBit(BarcodeFormat::Code93) |
    formatBit(BarcodeFormat::Codabar) | formatBit(BarcodeFormat::EAN8) | formatBit(BarcodeFormat::EAN13) |
    formatBit(BarcodeFormat::UPCA) | formatBit(BarcodeFormat::UPCE) | formatBit(BarcodeFormat::ITF);
constexpr FormatSet kDataBarFormats = formatBit(BarcodeFormat::DataBar) |
                                      formatBit(BarcodeFormat::DataBarExpanded) |
                                      formatBit(BarcodeFormat::DataBarLimited);
constexpr FormatSet kQrFormats = formatBit(BarcodeFormat::QRCode) | formatBit(BarcodeFormat::MicroQRCode);

// The name as the JSON carries it ("EAN-13", "QRCode", ...); "None" for None.
const char* formatName(BarcodeFormat f);
// The other way, exact match; None if unknown.
BarcodeFormat formatFromName(const char* name);
// "1d", "qr", "databar", "all" (all three), or names, separated by commas
// ("1d,qr", "EAN-13,QRCode").
// false on an unknown word.
bool parseFormatSet(const char* text, FormatSet& out);

struct Point {
    int16_t x = 0;
    int16_t y = 0;
};

// The most text a read carries. A longer symbol (a big QR code) is cut
// here and marked truncated. 1D symbols are far shorter.
constexpr size_t kMaxText = 512;

// One decoded barcode.
struct BarcodeRead {
    BarcodeFormat format = BarcodeFormat::None;
    bool          truncated = false;   // the symbol held more than kMaxText bytes
    uint16_t      len = 0;             // bytes in text, not counting the NUL
    Point         corners[4];          // top-left, top-right, bottom-right, bottom-left, in image pixels
    char          text[kMaxText + 1] = {};   // as the decoder gave it (UTF-8 expected, not guaranteed), NUL-ended

    // Copies up to kMaxText bytes of s (s need not be NUL-ended).
    void setText(const char* s, size_t n);
};

}  // namespace vision
