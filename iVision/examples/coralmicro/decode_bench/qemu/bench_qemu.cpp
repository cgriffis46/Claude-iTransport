// The decode bench's code under QEMU's Cortex-M7 (mps2-an500), built as the
// Coral board builds it: Arm GCC 9.3.1, newlib-nano, -fno-exceptions -fno-rtti
// except ZXing (-fexceptions -frtti, NDEBUG, the single-thread call_once).
// It reads the test images from the PC through semihosting and prints the
// bench's lines for tryHarder and the fast settings, which run_qemu_check.sh
// compares with decode_bench_host's on the PC (times left out: QEMU's mean
// nothing). It shows the board's ZXing build reads what the PC's does,
// including the exceptions ZXing throws and catches inside the QR decoder.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "DecodeBench.h"
#include "PnmImage.h"
#include "ZXingDecoder.h"
#include "zxing_exception_check.h"

#ifndef BENCH_IMAGES_DIR
#error "define BENCH_IMAGES_DIR"
#endif

using namespace vision;

namespace {
uint64_t noClock(void*) { return 0; }
void     printLine(void*, const char* line) { std::printf("%s\n", line); }

class CatchingDecoder : public iBarcodeDecoder {
public:
    explicit CatchingDecoder(iBarcodeDecoder& inner) : inner_(inner) {}
    size_t decode(const GrayImage& img, BarcodeRead* out, size_t max) override {
        try {
            return inner_.decode(img, out, max);
        } catch (...) {
            ++escaped;
            return 0;
        }
    }
    uint32_t escaped = 0;

private:
    iBarcodeDecoder& inner_;
};

struct Image {
    std::string name, text;
    BenchExpect expect;
    PnmImage    img;
};
}  // namespace

int main() {
    const int exceptionChecks = zxingExceptionChecksPassed();
    std::printf("exception checks passed: %d of 2\n", exceptionChecks);
    if (exceptionChecks != 2) return 3;

    const std::string dir = BENCH_IMAGES_DIR;
    std::FILE*        f = std::fopen((dir + "/expected.txt").c_str(), "r");
    if (f == nullptr) {
        std::printf("can't open %s/expected.txt\n", dir.c_str());
        return 2;
    }
    std::vector<Image> images;
    char               buf[600];
    while (std::fgets(buf, sizeof buf, f) != nullptr) {
        const char* file = nullptr;
        BenchExpect e;
        if (!DecodeBench::parseExpectLine(buf, &file, &e)) continue;
        const std::string name = file;
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".pgm") != 0) continue;
        images.emplace_back();
        Image& im = images.back();
        im.name = name;
        im.text = e.text;
        im.expect.format = e.format;
        std::string err;
        if (!im.img.load(dir + "/" + name, &err)) {
            std::printf("%s\n", err.c_str());
            return 2;
        }
    }
    std::fclose(f);
    for (Image& im : images) im.expect.text = im.text.c_str();

    std::vector<uint8_t> frame(324 * 324);
    int                  status = 0;
    for (int pass = 0; pass < 2; ++pass) {
        ZXingDecoder::Config cfg;
        if (pass == 1) {
            cfg.tryHarder = false;
            cfg.tryRotate = false;
            cfg.tryDownscale = false;
        }
        ZXingDecoder    zx(cfg);
        CatchingDecoder dec(zx);
        DecodeBench     bench(dec, noClock);
        std::printf("== %s\n", pass == 0 ? "tryHarder" : "fast");
        for (Image& im : images) {
            GrayImage src;
            src.data = im.img.px.data();
            src.width = im.img.width;
            src.height = im.img.height;
            src.stride = im.img.width;
            bench.runScaled(im.name.c_str(), src, im.expect, DecodeBench::kDefaultScales, 6, frame.data(), 324, 1,
                            printLine, nullptr);
        }
        bench.runEmpty(frame.data(), 324, 1, printLine, nullptr);
        char line[200];
        DecodeBench::formatTotals(line, sizeof line, bench.totals());
        std::printf("%s\n", line);
        std::printf("exceptions escaping ZXing: %lu\n", static_cast<unsigned long>(dec.escaped));
        if (dec.escaped != 0 || bench.totals().wrong != 0 || bench.totals().falseReads != 0) status = 1;
    }
    return status;
}
