#pragma once
#include <cstddef>
#include <cstdint>
#include "ImageScale.h"
#include "VisionTypes.h"
#include "iBarcodeDecoder.h"

namespace vision {

// What one bench image should give: a format and its text, or nothing
// (format None: a picture with no code in it).
struct BenchExpect {
    BarcodeFormat format = BarcodeFormat::None;
    const char*   text = "";
};

enum class BenchOutcome : uint8_t {
    Read,        // the expected code, exactly
    Missed,      // nothing read
    Wrong,       // something read, but not the expected code (a misread)
    NoneOk,      // nothing expected, nothing read
    FalseRead,   // nothing expected, something read
};

struct BenchResult {
    BenchOutcome outcome = BenchOutcome::Missed;
    uint8_t      reads = 0;        // codes the decoder reported (last run)
    bool         unstable = false; // the runs didn't all report the same number
    uint32_t     minUs = 0, medianUs = 0, maxUs = 0;
    char         got[48] = {};     // the first read's text, cut short (for Wrong and FalseRead)
};

// Times one decoder on one image, `repeats` times (1..kMaxRepeats), and
// says whether it read what it should. Platform-free: the clock is a
// function giving microseconds (std::chrono on the PC, TimerMicros() on
// the Coral board), so the PC run and the board's run print the same
// lines. Keeps running totals. No allocation (the reads live in the
// object: about 2 KB).
class DecodeBench {
public:
    typedef uint64_t (*MicrosFn)(void* ctx);
    static constexpr unsigned kMaxRepeats = 31;
    static constexpr size_t   kMaxReads = 4;

    struct Totals {
        uint32_t cases = 0, read = 0, missed = 0, wrong = 0, noneOk = 0, falseReads = 0, unstable = 0;
        uint64_t medianSumUs = 0;   // the sum of every case's median
        uint32_t worstUs = 0;       // the slowest single run
    };

    DecodeBench(iBarcodeDecoder& decoder, MicrosFn now, void* ctx = nullptr)
        : dec_(decoder), now_(now), ctx_(ctx) {}

    BenchResult run(const GrayImage& img, const BenchExpect& expect, unsigned repeats);

    const Totals& totals() const { return totals_; }
    void          resetTotals() { totals_ = Totals(); }

    static const char* outcomeName(BenchOutcome o);

    // One report line (no newline), the same on every platform:
    //   "ean13.pgm  100%  230x80   read    EAN-13 med 1.234 ms min 1.200 max 1.300"
    // `scalePct` 0 leaves the scale and size out (a camera frame). Returns
    // the length written (cut to cap - 1).
    static size_t formatLine(char* out, size_t cap, const char* name, unsigned scalePct,
                             const Placement& where, const BenchExpect& expect, const BenchResult& r);
    // "cases 16  read 12  missed 3  wrong 0  false 0  median sum 12.345 ms  worst 2.345 ms"
    static size_t formatTotals(char* out, size_t cap, const Totals& t);

    // A line of an expected.txt: "file|format|text" (format "-" for no code,
    // text "-" then too). The pieces are written NUL-ended into `line`
    // itself; the pointers point into it. False for a blank line, a comment
    // (#) or a line without two '|'.
    static bool parseExpectLine(char* line, const char** file, BenchExpect* expect);

    // A frame of pseudo-random grey (a fixed LCG from `seed`, uniform in
    // 0..255): the bench's "nothing here" picture, where any read is a false
    // one. The same bytes on every platform.
    static void noiseFrame(uint8_t* dst, size_t n, uint32_t seed);

    // The bench's loops, shared by the PC tool, the Coral app and the QEMU
    // run so their lines match. Each report line goes to emit(ctx, line).
    typedef void (*LineFn)(void* ctx, const char* line);
    // `src` scaled by each of scalesPct, centred in a frameSize square frame
    // (filled with src's corner pixel), decoded `repeats` times. A scale the
    // frame can't hold gives a "too big for the frame" line.
    void runScaled(const char* name, const GrayImage& src, const BenchExpect& expect, const unsigned* scalesPct,
                   size_t nScales, uint8_t* frame, uint16_t frameSize, unsigned repeats, LineFn emit, void* ctx);
    // The pictures with no code: a flat grey frame, then noiseFrame() with
    // seeds 1..4. Any read is false.
    void runEmpty(uint8_t* frame, uint16_t frameSize, unsigned repeats, LineFn emit, void* ctx);
    // The scales the bench uses unless told otherwise: 150 125 100 75 60 50.
    static const unsigned kDefaultScales[6];

private:
    iBarcodeDecoder& dec_;
    MicrosFn         now_;
    void*            ctx_;
    Totals           totals_;
    BarcodeRead      reads_[kMaxReads];
};

}  // namespace vision
