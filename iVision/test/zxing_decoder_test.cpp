// ZXingDecoder against codes drawn by other programs (test/images, made by
// tools/make_images.py with python-barcode and segno), then the same codes
// put into a camera-like frame and made worse step by step: fewer pixels a
// module, motion blur across the bars, noise, a turn. Prints where reading
// stops, and the decode time for full-size frames (on this PC, not a Pi).
//
// What the sweep shows is ZXing's behaviour on these synthetic frames, not
// a real camera's: real blur, focus, glare and print quality differ.
//
//   (built by CMake with ZXING_DIR; see iVision/CMakeLists.txt)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>
#include "PnmImage.h"
#include "ZXingDecoder.h"

using namespace vision;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("  FAIL: %s\n", what.c_str());
    }
}

struct Img {
    int                w = 0, h = 0;
    std::vector<float> v;   // 0..255
    Img() = default;
    Img(int W, int H, float fill) : w(W), h(H), v(static_cast<size_t>(W) * H, fill) {}
    float& at(int x, int y) { return v[static_cast<size_t>(y) * w + x]; }
    float  at(int x, int y) const { return v[static_cast<size_t>(y) * w + x]; }
};

static Img fromPnm(const PnmImage& p) {
    Img i(p.width, p.height, 0);
    for (size_t k = 0; k < p.px.size(); ++k) i.v[k] = p.px[k];
    return i;
}

static std::vector<uint8_t> toBytes(const Img& i) {
    std::vector<uint8_t> b(i.v.size());
    for (size_t k = 0; k < b.size(); ++k) b[k] = static_cast<uint8_t>(std::lround(std::max(0.f, std::min(255.f, i.v[k]))));
    return b;
}

// Area resampling along one axis by scale s (out = in * s): each output
// pixel is the mean of the input it covers, with fractional edges.
static Img resampleX(const Img& in, double s) {
    const int out = std::max(1, static_cast<int>(std::lround(in.w * s)));
    Img       r(out, in.h, 0);
    for (int x = 0; x < out; ++x) {
        const double a = x / s, b = (x + 1) / s;
        for (int y = 0; y < in.h; ++y) {
            double sum = 0, wsum = 0;
            for (int k = static_cast<int>(std::floor(a)); k < static_cast<int>(std::ceil(b)); ++k) {
                if (k < 0 || k >= in.w) continue;
                const double wgt = std::min<double>(k + 1, b) - std::max<double>(k, a);
                sum += wgt * in.at(k, y);
                wsum += wgt;
            }
            r.at(x, y) = static_cast<float>(wsum > 0 ? sum / wsum : 255);
        }
    }
    return r;
}
static Img transpose(const Img& in) {
    Img r(in.h, in.w, 0);
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x) r.at(y, x) = in.at(x, y);
    return r;
}
static Img resample(const Img& in, double s) { return transpose(resampleX(transpose(resampleX(in, s)), s)); }

// Motion along x by len pixels (a box, fractional at its ends).
static Img motionBlurX(const Img& in, double len) {
    if (len <= 1.0) {   // shorter than a pixel: a mix with the neighbour
        Img r = in;
        const double f = std::max(0.0, len - 0.0);
        for (int y = 0; y < in.h; ++y)
            for (int x = 0; x + 1 < in.w; ++x)
                r.at(x, y) = static_cast<float>((1 - f / 2) * in.at(x, y) + (f / 2) * in.at(x + 1, y));
        return r;
    }
    Img r = in;
    for (int y = 0; y < in.h; ++y)
        for (int x = 0; x < in.w; ++x) {
            double sum = 0, wsum = 0;
            const double a = x - len / 2, b = x + len / 2;
            for (int k = static_cast<int>(std::floor(a)); k < static_cast<int>(std::ceil(b)); ++k) {
                const int    kk = std::max(0, std::min(in.w - 1, k));
                const double wgt = std::min<double>(k + 1, b) - std::max<double>(k, a);
                sum += wgt * in.at(kk, y);
                wsum += wgt;
            }
            r.at(x, y) = static_cast<float>(sum / wsum);
        }
    return r;
}

static Img rotate(const Img& in, double deg, float fill) {
    const double a = deg * M_PI / 180, c = std::cos(a), s = std::sin(a);
    const int    W = static_cast<int>(std::ceil(std::fabs(in.w * c) + std::fabs(in.h * s)));
    const int    H = static_cast<int>(std::ceil(std::fabs(in.w * s) + std::fabs(in.h * c)));
    Img          r(W, H, fill);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const double dx = x - W / 2.0, dy = y - H / 2.0;
            const double sx = c * dx + s * dy + in.w / 2.0, sy = -s * dx + c * dy + in.h / 2.0;
            const int    x0 = static_cast<int>(std::floor(sx)), y0 = static_cast<int>(std::floor(sy));
            if (x0 < 0 || y0 < 0 || x0 + 1 >= in.w || y0 + 1 >= in.h) continue;
            const double fx = sx - x0, fy = sy - y0;
            r.at(x, y) = static_cast<float>((1 - fx) * (1 - fy) * in.at(x0, y0) + fx * (1 - fy) * in.at(x0 + 1, y0) +
                                            (1 - fx) * fy * in.at(x0, y0 + 1) + fx * fy * in.at(x0 + 1, y0 + 1));
        }
    return r;
}

// A camera-like frame: an uneven grey ground, the code printed at
// contrast lo..hi in the middle (its white kept white: a label), then
// noise of sigma.
static Img frame(const Img& code, int W, int H, float lo, float hi, double sigma, std::mt19937& rng) {
    W = std::max(W, code.w + 120);   // the whole code in view, with ground around it
    H = std::max(H, code.h + 120);
    Img f(W, H, 0);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) f.at(x, y) = static_cast<float>(150 + 50 * (1 - double(x) / W) - 30 * double(y) / H);
    const int ox = (W - code.w) / 2, oy = (H - code.h) / 2;
    for (int y = 0; y < code.h; ++y)
        for (int x = 0; x < code.w; ++x) {
            const int fx = ox + x, fy = oy + y;
            if (fx < 0 || fy < 0 || fx >= W || fy >= H) continue;
            f.at(fx, fy) = lo + (hi - lo) * code.at(x, y) / 255.f;
        }
    std::normal_distribution<double> n(0, sigma);
    if (sigma > 0)
        for (float& p : f.v) p = static_cast<float>(p + n(rng));
    return f;
}

struct Expect {
    std::string file, format, text;
};

static std::vector<Expect> loadExpected() {
    std::vector<Expect> e;
    std::ifstream       f(std::string(VISION_TEST_IMAGES) + "/expected.txt");
    std::string         line;
    while (std::getline(f, line)) {
        const size_t a = line.find('|'), b = line.find('|', a + 1);
        if (a == std::string::npos || b == std::string::npos) continue;
        e.push_back({line.substr(0, a), line.substr(a + 1, b - a - 1), line.substr(b + 1)});
    }
    return e;
}

// Decodes; true if exactly the expected code came back. A read with other
// text is a misread, which is counted separately (it must never happen).
static int g_misreads = 0;
static bool readsAs(ZXingDecoder& dec, const Img& img, const Expect& e) {
    const std::vector<uint8_t> b = toBytes(img);
    GrayImage                  g;
    g.data = b.data();
    g.width = static_cast<uint16_t>(img.w);
    g.height = static_cast<uint16_t>(img.h);
    g.stride = static_cast<uint32_t>(img.w);
    BarcodeRead out[4];
    const size_t n = dec.decode(g, out, 4);
    bool         ok = false;
    for (size_t i = 0; i < n; ++i) {
        if (e.text == out[i].text && e.format == formatName(out[i].format))
            ok = true;
        else {
            ++g_misreads;
            std::printf("\n  misread: %s '%s' (wanted %s '%s')\n", formatName(out[i].format), out[i].text,
                        e.format.c_str(), e.text.c_str());
        }
    }
    return ok;
}

static double ms(std::chrono::steady_clock::duration d) {
    return std::chrono::duration<double, std::milli>(d).count();
}

int main() {
    const std::vector<Expect> exp = loadExpected();
    check(exp.size() >= 8, "expected.txt read");
    ZXingDecoder dec;   // 1D and QR, as the node runs it

    std::printf("Codes drawn by python-barcode and segno\n");
    for (const Expect& e : exp) {
        if (e.file.find(".pgm") == std::string::npos) continue;
        PnmImage p;
        check(p.load(std::string(VISION_TEST_IMAGES) + "/" + e.file), e.file + " loads");
        GrayImage g;
        g.data = p.px.data();
        g.width = p.width;
        g.height = p.height;
        g.stride = p.width;
        BarcodeRead out[4];
        const size_t n = dec.decode(g, out, 4);
        const bool   ok = n == 1 && e.text == out[0].text && e.format == formatName(out[0].format);
        std::printf("  %-12s %-8s %-28s -> %s\n", e.file.c_str(), e.format.c_str(), e.text.c_str(),
                    n ? (std::string(formatName(out[0].format)) + " " + out[0].text).c_str() : "(nothing)");
        check(ok, e.file + " reads as " + e.format + " " + e.text);
        if (ok) check(out[0].corners[1].x > out[0].corners[0].x, e.file + ": corners in order (top-right right of top-left)");
    }

    // Only the formats asked for.
    {
        ZXingDecoder::Config c;
        c.formats = kQrFormats;
        ZXingDecoder qrOnly(c);
        PnmImage     p;
        p.load(std::string(VISION_TEST_IMAGES) + "/ean13.pgm");
        GrayImage g{p.px.data(), p.width, p.height, p.width};
        BarcodeRead out[2];
        check(qrOnly.decode(g, out, 2) == 0, "QR only: an EAN-13 isn't read");
        check(ZXingDecoder::toZXing(0) == 0, "no formats: nothing asked of ZXing");
        check(ZXingDecoder::gs1CheckDigitOk("00012345678905", 14) && ZXingDecoder::gs1CheckDigitOk("4006381333931", 13) &&
                  ZXingDecoder::gs1CheckDigitOk("036000291452", 12) && ZXingDecoder::gs1CheckDigitOk("96385074", 8),
              "GS1 check digits of the test codes (ITF-14, EAN-13, UPC-A, EAN-8)");
        check(!ZXingDecoder::gs1CheckDigitOk("0001234567", 10) && !ZXingDecoder::gs1CheckDigitOk("00012345678904", 14) &&
                  !ZXingDecoder::gs1CheckDigitOk("0001234567890A", 14) && !ZXingDecoder::gs1CheckDigitOk("5", 1),
              "the partial ITF read, a wrong digit, a letter, one digit: refused");
        check(ZXingDecoder::fromZXing(ZXingDecoder::toZXing(formatBit(BarcodeFormat::UPCE))) == BarcodeFormat::UPCE,
              "format mapping both ways");
    }

    // The sweep. Each source code is 2 px a module; scale s gives 2s.
    std::printf("\nIn a 640x480 frame (contrast 40..210, noise sigma 6): pixels a module (the narrow bar)\n");
    std::mt19937 rng(1217);
    const char*  sweepFiles[] = {"ean13.pgm", "code128.pgm", "code39.pgm", "itf.pgm", "qr.pgm"};
    const double pxPerModule[] = {1.0, 1.25, 1.5, 2.0, 2.5, 3.0, 4.0};
    std::printf("  %-12s", "");
    for (double p : pxPerModule) std::printf(" %5.2f", p);
    std::printf("\n");
    std::vector<Img>    src;
    std::vector<Expect> srcExp;
    for (const char* f : sweepFiles) {
        PnmImage p;
        p.load(std::string(VISION_TEST_IMAGES) + "/" + f);
        src.push_back(fromPnm(p));
        for (const Expect& e : exp)
            if (e.file == f) srcExp.push_back(e);
    }
    for (size_t i = 0; i < src.size(); ++i) {
        std::printf("  %-12s", sweepFiles[i]);
        for (double p : pxPerModule) {
            const Img  scaled = resample(src[i], p / 2.0);
            const bool ok = readsAs(dec, frame(scaled, 640, 480, 40, 210, 6, rng), srcExp[i]);
            std::printf(" %5s", ok ? "read" : "-");
            if (p >= 2.0) check(ok, std::string(sweepFiles[i]) + " reads at " + std::to_string(p) + " px a module");
        }
        std::printf("\n");
    }

    std::printf("\nMotion blur across the bars at 3 px a module (blur in modules)\n");
    const double blurModules[] = {0, 0.25, 0.5, 0.75, 1.0, 1.5};
    std::printf("  %-12s", "");
    for (double b : blurModules) std::printf(" %5.2f", b);
    std::printf("\n");
    for (size_t i = 0; i < src.size(); ++i) {
        std::printf("  %-12s", sweepFiles[i]);
        const Img scaled = resample(src[i], 1.5);
        for (double b : blurModules) {
            const bool ok = readsAs(dec, frame(motionBlurX(scaled, b * 3.0), 640, 480, 40, 210, 6, rng), srcExp[i]);
            std::printf(" %5s", ok ? "read" : "-");
            if (b <= 0.5) check(ok, std::string(sweepFiles[i]) + " reads with " + std::to_string(b) + " module of blur");
        }
        std::printf("\n");
    }

    std::printf("\nNoise (sigma) at 3 px a module, contrast 40..210\n");
    const double sigmas[] = {0, 10, 20, 30, 45};
    std::printf("  %-12s", "");
    for (double s : sigmas) std::printf(" %5.0f", s);
    std::printf("\n");
    for (size_t i = 0; i < src.size(); ++i) {
        std::printf("  %-12s", sweepFiles[i]);
        const Img scaled = resample(src[i], 1.5);
        for (double s : sigmas) {
            const bool ok = readsAs(dec, frame(scaled, 640, 480, 40, 210, s, rng), srcExp[i]);
            std::printf(" %5s", ok ? "read" : "-");
            if (s <= 10) check(ok, std::string(sweepFiles[i]) + " reads with noise " + std::to_string(s));
        }
        std::printf("\n");
    }

    std::printf("\nTurned (degrees) at 3 px a module\n");
    const double angles[] = {0, 5, 15, 30, 45, 90, 180};
    std::printf("  %-12s", "");
    for (double a : angles) std::printf(" %5.0f", a);
    std::printf("\n");
    for (size_t i = 0; i < src.size(); ++i) {
        std::printf("  %-12s", sweepFiles[i]);
        const Img scaled = resample(src[i], 1.5);
        for (double a : angles) {
            const bool ok = readsAs(dec, frame(rotate(scaled, a, 255), 640, 480, 40, 210, 6, rng), srcExp[i]);
            std::printf(" %5s", ok ? "read" : "-");
            if (a == 0 || a == 90 || a == 180) check(ok, std::string(sweepFiles[i]) + " reads turned " + std::to_string(a));
        }
        std::printf("\n");
    }

    // Nothing in the frame: nothing read, ever.
    {
        std::mt19937 r2(99);
        int          falseReads = 0;
        for (int k = 0; k < 50; ++k) {
            const Img                  empty = frame(Img(1, 1, 255), 640, 480, 40, 210, 4 + k % 30, r2);
            const std::vector<uint8_t> b = toBytes(empty);
            GrayImage                  g{b.data(), 640, 480, 640};
            BarcodeRead                out[4];
            falseReads += static_cast<int>(dec.decode(g, out, 4));
        }
        check(falseReads == 0, "50 frames with no code: nothing read");

        // Why DataBar is left out of "1d": ZXing reads codes out of noise.
        ZXingDecoder::Config c;
        c.formats = kDataBarFormats;
        ZXingDecoder db(c);
        std::mt19937 r3(99);
        int          dbReads = 0;
        for (int k = 0; k < 50; ++k) {
            const Img                  empty = frame(Img(1, 1, 255), 640, 480, 40, 210, 4 + k % 30, r3);
            const std::vector<uint8_t> b = toBytes(empty);
            GrayImage                  g{b.data(), 640, 480, 640};
            BarcodeRead                out[4];
            dbReads += static_cast<int>(db.decode(g, out, 4));
        }
        std::printf("  with DataBar asked for: %d false reads in the same 50 frames\n", dbReads);
        check(dbReads > 0, "DataBar still misreads noise (if this fails, ZXing fixed it: look again at kLinearFormats)");
    }
    std::printf("\nmisreads (a code read with the wrong text or format): %d; ITF reads dropped by the length "
                "and check digit: %u\n", g_misreads, dec.rejected());
    check(g_misreads == 0, "no misreads in the whole sweep");

    // Decode time on full-size frames (this PC; the Pi 5 will differ).
    std::printf("\nDecode time, one EAN-13 at 3 px a module (this PC, not a Pi)\n");
    struct Size {
        int         w, h;
        const char* what;
    } sizes[] = {{640, 480, "640x480"}, {1456, 1088, "1456x1088 (Global Shutter Camera)"}, {1920, 1080, "1920x1080"}};
    for (const Size& s : sizes) {
        const Img                  f = frame(resample(src[0], 1.5), s.w, s.h, 40, 210, 6, rng);
        const std::vector<uint8_t> b = toBytes(f);
        GrayImage                  g{b.data(), static_cast<uint16_t>(s.w), static_cast<uint16_t>(s.h), static_cast<uint32_t>(s.w)};
        for (int hard = 1; hard >= 0; --hard) {
            ZXingDecoder::Config c;
            c.tryHarder = hard != 0;
            c.tryRotate = hard != 0;
            ZXingDecoder d(c);
            BarcodeRead  out[4];
            size_t       n = 0;
            const auto   t0 = std::chrono::steady_clock::now();
            const int    reps = 5;
            for (int k = 0; k < reps; ++k) n = d.decode(g, out, 4);
            const double each = ms(std::chrono::steady_clock::now() - t0) / reps;
            std::printf("  %-36s tryHarder %-3s %7.1f ms  %s\n", s.what, hard ? "on" : "off", each, n ? "read" : "-");
            if (hard) check(n == 1 && std::strcmp(out[0].text, "4006381333931") == 0, std::string(s.what) + ": read");
        }
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
