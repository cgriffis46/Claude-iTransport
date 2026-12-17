#include "VisionTypes.h"
#include <cstring>

namespace vision {

namespace {
struct NameEntry {
    BarcodeFormat f;
    const char*   name;
};
// ZXing-C++ 2.3's names for the same formats (ToString(BarcodeFormat)), so
// what the JSON says matches what ZXing's own tools print.
const NameEntry kNames[] = {
    {BarcodeFormat::Code128, "Code128"},
    {BarcodeFormat::Code39, "Code39"},
    {BarcodeFormat::Code93, "Code93"},
    {BarcodeFormat::Codabar, "Codabar"},
    {BarcodeFormat::EAN8, "EAN-8"},
    {BarcodeFormat::EAN13, "EAN-13"},
    {BarcodeFormat::UPCA, "UPC-A"},
    {BarcodeFormat::UPCE, "UPC-E"},
    {BarcodeFormat::ITF, "ITF"},
    {BarcodeFormat::DataBar, "DataBar"},
    {BarcodeFormat::DataBarExpanded, "DataBarExpanded"},
    {BarcodeFormat::DataBarLimited, "DataBarLimited"},
    {BarcodeFormat::QRCode, "QRCode"},
    {BarcodeFormat::MicroQRCode, "MicroQRCode"},
    {BarcodeFormat::Other, "Other"},
};
}  // namespace

const char* formatName(BarcodeFormat f) {
    for (const NameEntry& e : kNames)
        if (e.f == f) return e.name;
    return "None";
}

BarcodeFormat formatFromName(const char* name) {
    if (name == nullptr) return BarcodeFormat::None;
    for (const NameEntry& e : kNames)
        if (std::strcmp(e.name, name) == 0) return e.f;
    return BarcodeFormat::None;
}

bool parseFormatSet(const char* text, FormatSet& out) {
    if (text == nullptr || *text == '\0') return false;
    FormatSet set = 0;
    const char* p = text;
    while (true) {
        const char* end = std::strchr(p, ',');
        const size_t n = end ? static_cast<size_t>(end - p) : std::strlen(p);
        char word[32];
        if (n == 0 || n >= sizeof word) return false;
        std::memcpy(word, p, n);
        word[n] = '\0';
        if (std::strcmp(word, "1d") == 0) {
            set |= kLinearFormats;
        } else if (std::strcmp(word, "qr") == 0) {
            set |= kQrFormats;
        } else if (std::strcmp(word, "databar") == 0) {
            set |= kDataBarFormats;
        } else if (std::strcmp(word, "all") == 0) {
            set |= kLinearFormats | kQrFormats | kDataBarFormats;
        } else {
            const BarcodeFormat f = formatFromName(word);
            if (f == BarcodeFormat::None || f == BarcodeFormat::Other) return false;
            set |= formatBit(f);
        }
        if (end == nullptr) break;
        p = end + 1;
    }
    out = set;
    return true;
}

void BarcodeRead::setText(const char* s, size_t n) {
    truncated = n > kMaxText;
    if (truncated) n = kMaxText;
    if (n > 0) std::memcpy(text, s, n);
    text[n] = '\0';
    len = static_cast<uint16_t>(n);
}

}  // namespace vision
