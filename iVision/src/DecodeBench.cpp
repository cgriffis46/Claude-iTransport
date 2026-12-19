#include "DecodeBench.h"
#include <cstdio>
#include <cstring>

namespace vision {

namespace {
void sortUs(uint32_t* v, unsigned n) {   // insertion sort: n <= 31
    for (unsigned i = 1; i < n; ++i) {
        const uint32_t x = v[i];
        unsigned       j = i;
        for (; j > 0 && v[j - 1] > x; --j) v[j] = v[j - 1];
        v[j] = x;
    }
}

// "1.234" (ms) from microseconds, without floating point printf.
void msText(char* out, size_t cap, uint64_t us) {
    std::snprintf(out, cap, "%lu.%03lu", static_cast<unsigned long>(us / 1000),
                  static_cast<unsigned long>(us % 1000));
}

bool sameText(const BarcodeRead& r, const char* text) {
    const size_t n = std::strlen(text);
    return r.len == n && std::memcmp(r.text, text, n) == 0;
}
}  // namespace

BenchResult DecodeBench::run(const GrayImage& img, const BenchExpect& expect, unsigned repeats) {
    BenchResult r;
    if (repeats == 0) repeats = 1;
    if (repeats > kMaxRepeats) repeats = kMaxRepeats;
    uint32_t times[kMaxRepeats];
    size_t   n = 0;
    for (unsigned i = 0; i < repeats; ++i) {
        const uint64_t t0 = now_(ctx_);
        const size_t   got = dec_.decode(img, reads_, kMaxReads);
        const uint64_t dt = now_(ctx_) - t0;
        times[i] = dt > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(dt);
        if (i > 0 && got != n) r.unstable = true;
        n = got;
    }
    sortUs(times, repeats);
    r.minUs = times[0];
    r.maxUs = times[repeats - 1];
    r.medianUs = times[repeats / 2];
    r.reads = static_cast<uint8_t>(n);

    if (expect.format == BarcodeFormat::None) {
        r.outcome = n == 0 ? BenchOutcome::NoneOk : BenchOutcome::FalseRead;
    } else if (n == 0) {
        r.outcome = BenchOutcome::Missed;
    } else {
        r.outcome = BenchOutcome::Wrong;
        for (size_t i = 0; i < n; ++i) {
            if (reads_[i].format == expect.format && sameText(reads_[i], expect.text)) {
                r.outcome = BenchOutcome::Read;
                break;
            }
        }
    }
    if (n > 0 && r.outcome != BenchOutcome::Read) {
        std::snprintf(r.got, sizeof r.got, "%s %.*s", formatName(reads_[0].format),
                      static_cast<int>(sizeof r.got - 16), reads_[0].text);
    }

    ++totals_.cases;
    switch (r.outcome) {
    case BenchOutcome::Read: ++totals_.read; break;
    case BenchOutcome::Missed: ++totals_.missed; break;
    case BenchOutcome::Wrong: ++totals_.wrong; break;
    case BenchOutcome::NoneOk: ++totals_.noneOk; break;
    case BenchOutcome::FalseRead: ++totals_.falseReads; break;
    }
    if (r.unstable) ++totals_.unstable;
    totals_.medianSumUs += r.medianUs;
    if (r.maxUs > totals_.worstUs) totals_.worstUs = r.maxUs;
    return r;
}

const char* DecodeBench::outcomeName(BenchOutcome o) {
    switch (o) {
    case BenchOutcome::Read: return "read";
    case BenchOutcome::Missed: return "MISSED";
    case BenchOutcome::Wrong: return "WRONG";
    case BenchOutcome::NoneOk: return "none";
    case BenchOutcome::FalseRead: return "FALSE";
    }
    return "?";
}

size_t DecodeBench::formatLine(char* out, size_t cap, const char* name, unsigned scalePct,
                               const Placement& where, const BenchExpect& expect, const BenchResult& r) {
    if (out == nullptr || cap == 0) return 0;
    char med[24], mn[24], mx[24], size[16] = "";
    msText(med, sizeof med, r.medianUs);
    msText(mn, sizeof mn, r.minUs);
    msText(mx, sizeof mx, r.maxUs);
    char scale[12] = "";
    if (scalePct != 0) {
        std::snprintf(scale, sizeof scale, "%u%%", scalePct);
        std::snprintf(size, sizeof size, "%ux%u", static_cast<unsigned>(where.w), static_cast<unsigned>(where.h));
    }
    const char* what = expect.format == BarcodeFormat::None ? "-" : formatName(expect.format);
    int len = std::snprintf(out, cap, "%-14s %5s %-8s %-6s %-8s med %s ms  min %s  max %s%s%s%s", name, scale, size,
                            outcomeName(r.outcome), what, med, mn, mx, r.unstable ? "  unstable" : "",
                            r.got[0] ? "  got: " : "", r.got);
    if (len < 0) {
        out[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(len) < cap ? static_cast<size_t>(len) : cap - 1;
}

size_t DecodeBench::formatTotals(char* out, size_t cap, const Totals& t) {
    if (out == nullptr || cap == 0) return 0;
    char sum[24], worst[24];
    msText(sum, sizeof sum, t.medianSumUs);
    msText(worst, sizeof worst, t.worstUs);
    int len = std::snprintf(out, cap,
                            "cases %lu  read %lu  missed %lu  wrong %lu  none %lu  false %lu  unstable %lu  "
                            "median sum %s ms  worst %s ms",
                            static_cast<unsigned long>(t.cases), static_cast<unsigned long>(t.read),
                            static_cast<unsigned long>(t.missed), static_cast<unsigned long>(t.wrong),
                            static_cast<unsigned long>(t.noneOk), static_cast<unsigned long>(t.falseReads),
                            static_cast<unsigned long>(t.unstable), sum, worst);
    if (len < 0) {
        out[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(len) < cap ? static_cast<size_t>(len) : cap - 1;
}

bool DecodeBench::parseExpectLine(char* line, const char** file, BenchExpect* expect) {
    if (line == nullptr || file == nullptr || expect == nullptr) return false;
    // Strip the line end.
    size_t n = std::strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
    if (n == 0 || line[0] == '#') return false;
    char* a = std::strchr(line, '|');
    if (a == nullptr) return false;
    char* b = std::strchr(a + 1, '|');
    if (b == nullptr) return false;
    *a = '\0';
    *b = '\0';
    *file = line;
    const char* fmt = a + 1;
    if (std::strcmp(fmt, "-") == 0) {
        expect->format = BarcodeFormat::None;
        expect->text = "";
    } else {
        expect->format = formatFromName(fmt);
        if (expect->format == BarcodeFormat::None) return false;
        expect->text = b + 1;
    }
    return true;
}

void DecodeBench::noiseFrame(uint8_t* dst, size_t n, uint32_t seed) {
    uint32_t x = seed;
    for (size_t i = 0; i < n; ++i) {
        x = x * 1664525u + 1013904223u;   // Numerical Recipes' LCG
        dst[i] = static_cast<uint8_t>(x >> 24);
    }
}

const unsigned DecodeBench::kDefaultScales[6] = {150, 125, 100, 75, 60, 50};

void DecodeBench::runScaled(const char* name, const GrayImage& src, const BenchExpect& expect,
                            const unsigned* scalesPct, size_t nScales, uint8_t* frame, uint16_t frameSize,
                            unsigned repeats, LineFn emit, void* ctx) {
    if (!src.valid() || frame == nullptr || emit == nullptr) return;
    GrayImage view;
    view.data = frame;
    view.width = frameSize;
    view.height = frameSize;
    view.stride = frameSize;
    char line[200];
    for (size_t i = 0; i < nScales; ++i) {
        const unsigned pct = scalesPct[i];
        Placement      where;
        if (!placeScaled(src, pct * 10, frame, frameSize, frameSize, src.data[0], &where)) {
            std::snprintf(line, sizeof line, "%-14s %4u%% %lux%lu    too big for the frame", name, pct,
                          static_cast<unsigned long>(scaledSize(src.width, pct * 10)),
                          static_cast<unsigned long>(scaledSize(src.height, pct * 10)));
            emit(ctx, line);
            continue;
        }
        const BenchResult r = run(view, expect, repeats);
        formatLine(line, sizeof line, name, pct, where, expect, r);
        emit(ctx, line);
    }
}

void DecodeBench::runEmpty(uint8_t* frame, uint16_t frameSize, unsigned repeats, LineFn emit, void* ctx) {
    if (frame == nullptr || emit == nullptr) return;
    GrayImage view;
    view.data = frame;
    view.width = frameSize;
    view.height = frameSize;
    view.stride = frameSize;
    const size_t n = static_cast<size_t>(frameSize) * frameSize;
    BenchExpect  none;
    Placement    full;
    full.w = full.h = frameSize;
    char line[200];
    std::memset(frame, 128, n);
    BenchResult r = run(view, none, repeats);
    formatLine(line, sizeof line, "grey", 100, full, none, r);
    emit(ctx, line);
    for (uint32_t seed = 1; seed <= 4; ++seed) {
        noiseFrame(frame, n, seed);
        char name[16];
        std::snprintf(name, sizeof name, "noise%lu", static_cast<unsigned long>(seed));
        r = run(view, none, repeats);
        formatLine(line, sizeof line, name, 100, full, none, r);
        emit(ctx, line);
    }
}

}  // namespace vision
