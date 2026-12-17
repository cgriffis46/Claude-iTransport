#include "ZXingDecoder.h"
#include <algorithm>
#include "ReadBarcode.h"

namespace vision {

namespace {
struct Map {
    BarcodeFormat        ours;
    ZXing::BarcodeFormat theirs;
};
const Map kMap[] = {
    {BarcodeFormat::Code128, ZXing::BarcodeFormat::Code128},
    {BarcodeFormat::Code39, ZXing::BarcodeFormat::Code39},
    {BarcodeFormat::Code93, ZXing::BarcodeFormat::Code93},
    {BarcodeFormat::Codabar, ZXing::BarcodeFormat::Codabar},
    {BarcodeFormat::EAN8, ZXing::BarcodeFormat::EAN8},
    {BarcodeFormat::EAN13, ZXing::BarcodeFormat::EAN13},
    {BarcodeFormat::UPCA, ZXing::BarcodeFormat::UPCA},
    {BarcodeFormat::UPCE, ZXing::BarcodeFormat::UPCE},
    {BarcodeFormat::ITF, ZXing::BarcodeFormat::ITF},
    {BarcodeFormat::DataBar, ZXing::BarcodeFormat::DataBar},
    {BarcodeFormat::DataBarExpanded, ZXing::BarcodeFormat::DataBarExpanded},
    {BarcodeFormat::DataBarLimited, ZXing::BarcodeFormat::DataBarLimited},
    {BarcodeFormat::QRCode, ZXing::BarcodeFormat::QRCode},
    {BarcodeFormat::MicroQRCode, ZXing::BarcodeFormat::MicroQRCode},
};

int16_t clamp16(int v) { return static_cast<int16_t>(std::max(-32768, std::min(32767, v))); }
}  // namespace

bool ZXingDecoder::gs1CheckDigitOk(const char* d, size_t n) {
    if (n < 2) return false;
    unsigned sum = 0;
    for (size_t i = 0; i + 1 < n; ++i) {
        if (d[i] < '0' || d[i] > '9') return false;
        const unsigned v = static_cast<unsigned>(d[i] - '0');
        sum += ((n - 1 - i) % 2 == 1) ? 3 * v : v;   // the digit next to the check digit weighs 3
    }
    if (d[n - 1] < '0' || d[n - 1] > '9') return false;
    return (10 - sum % 10) % 10 == static_cast<unsigned>(d[n - 1] - '0');
}

int ZXingDecoder::toZXing(FormatSet set) {
    int z = 0;
    for (const Map& m : kMap)
        if (set & formatBit(m.ours)) z |= static_cast<int>(m.theirs);
    return z;
}

BarcodeFormat ZXingDecoder::fromZXing(int zxingFormat) {
    for (const Map& m : kMap)
        if (static_cast<int>(m.theirs) == zxingFormat) return m.ours;
    return BarcodeFormat::Other;
}

size_t ZXingDecoder::decode(const GrayImage& img, BarcodeRead* out, size_t max) {
    if (!img.valid() || out == nullptr || max == 0) return 0;
    const int formats = toZXing(cfg_.formats);
    if (formats == 0) return 0;

    ZXing::ReaderOptions opts;
    opts.setFormats(static_cast<ZXing::BarcodeFormat>(formats));
    opts.setTryHarder(cfg_.tryHarder);
    opts.setTryRotate(cfg_.tryRotate);
    opts.setTryInvert(cfg_.tryInvert);
    opts.setTryDownscale(cfg_.tryDownscale);
    opts.setMinLineCount(cfg_.minLineCount);
    opts.setMaxNumberOfSymbols(static_cast<uint8_t>(std::min<size_t>(max, 255)));
    opts.setTextMode(cfg_.plainText ? ZXing::TextMode::Plain : ZXing::TextMode::HRI);

    const ZXing::ImageView view(img.data, img.width, img.height, ZXing::ImageFormat::Lum,
                                static_cast<int>(img.stride));
    const ZXing::Barcodes found = ZXing::ReadBarcodes(view, opts);

    size_t n = 0;
    for (const ZXing::Barcode& b : found) {
        if (n == max) break;
        if (!b.isValid()) continue;
        const BarcodeFormat f = fromZXing(static_cast<int>(b.format()));
        const std::string   text = b.text();
        if (f == BarcodeFormat::ITF &&
            ((cfg_.itfLength != 0 && text.size() != cfg_.itfLength) ||
             (cfg_.itfCheckDigit && !gs1CheckDigitOk(text.data(), text.size())))) {
            ++rejected_;
            continue;
        }
        BarcodeRead& r = out[n++];
        r.format = f;
        r.setText(text.data(), text.size());
        const ZXing::Position& p = b.position();
        for (int i = 0; i < 4; ++i) {
            r.corners[i].x = clamp16(p[i].x);
            r.corners[i].y = clamp16(p[i].y);
        }
    }
    return n;
}

}  // namespace vision
