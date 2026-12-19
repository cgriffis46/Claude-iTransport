// The decode bench on a PC: the same core (DecodeBench, placeScaled) and the
// same lines as the Coral Dev Board Micro's bench (examples/coralmicro/
// decode_bench), so the two can be compared line by line, and a prediction
// of what a 324 x 324 camera can read before the board runs it.
//
// Each image listed in <dir>/expected.txt (PGM/PPM only) is scaled by each
// --scales percentage and centred in a --frame x --frame picture (the
// Coral's camera is 324 x 324), then decoded --repeats times.
//
//   decode_bench_host --images iVision/test/images [--frame 324]
//                     [--scales 150,125,100,75,60,50] [--repeats 5] [--fast]
//
// Exit 0 when nothing was misread or read out of nothing (missed codes are
// what the bench is there to find), 1 on a wrong or false read, 2 on a bad
// command line or missing images.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include "DecodeBench.h"
#include "ImageScale.h"
#include "PnmImage.h"
#include "ZXingDecoder.h"

using namespace vision;

namespace {
uint64_t hostMicros(void*) {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

bool endsWith(const std::string& s, const char* tail) {
    const size_t n = std::strlen(tail);
    return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
}

void printLine(void*, const char* line) { std::printf("%s\n", line); }

int usage() {
    std::fprintf(stderr,
                 "usage: decode_bench_host --images DIR [--frame N] [--scales P,P,...] [--repeats N] [--fast]\n");
    return 2;
}
}  // namespace

int main(int argc, char** argv) {
    std::string           dir;
    unsigned              frame = 324, repeats = 5;
    bool                  fast = false;
    std::vector<unsigned> scales(DecodeBench::kDefaultScales, DecodeBench::kDefaultScales + 6);
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto              next = [&](unsigned long& v) {
            if (i + 1 >= argc) return false;
            char* end = nullptr;
            v = std::strtoul(argv[++i], &end, 10);
            return end != nullptr && *end == '\0';
        };
        unsigned long v = 0;
        if (a == "--images" && i + 1 < argc) {
            dir = argv[++i];
        } else if (a == "--frame" && next(v) && v >= 16 && v <= 4096) {
            frame = static_cast<unsigned>(v);
        } else if (a == "--repeats" && next(v) && v >= 1 && v <= DecodeBench::kMaxRepeats) {
            repeats = static_cast<unsigned>(v);
        } else if (a == "--scales" && i + 1 < argc) {
            scales.clear();
            std::string list = argv[++i];
            size_t      pos = 0;
            while (pos <= list.size()) {
                const size_t  comma = list.find(',', pos);
                const std::string item = list.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
                char*         end = nullptr;
                const unsigned long p = std::strtoul(item.c_str(), &end, 10);
                if (item.empty() || *end != '\0' || p == 0 || p > 1000) return usage();
                scales.push_back(static_cast<unsigned>(p));
                if (comma == std::string::npos) break;
                pos = comma + 1;
            }
        } else if (a == "--fast") {
            fast = true;
        } else {
            return usage();
        }
    }
    if (dir.empty()) return usage();

    std::ifstream list(dir + "/expected.txt");
    if (!list) {
        std::fprintf(stderr, "can't open %s/expected.txt\n", dir.c_str());
        return 2;
    }

    ZXingDecoder::Config cfg;
    if (fast) {
        cfg.tryHarder = false;
        cfg.tryRotate = false;
        cfg.tryDownscale = false;
    }
    ZXingDecoder decoder(cfg);
    DecodeBench  bench(decoder, hostMicros);
    std::vector<uint8_t> canvas(static_cast<size_t>(frame) * frame);

    std::printf("decode bench (PC): frame %ux%u, %s, %u runs each\n", frame, frame,
                fast ? "fast (tryHarder, tryRotate, tryDownscale off)" : "tryHarder on", repeats);
    std::string line;
    int         images = 0;
    while (std::getline(list, line)) {
        std::vector<char> buf(line.begin(), line.end());
        buf.push_back('\0');
        const char* file = nullptr;
        BenchExpect expect;
        if (!DecodeBench::parseExpectLine(buf.data(), &file, &expect)) continue;
        const std::string name = file;
        if (!endsWith(name, ".pgm") && !endsWith(name, ".ppm")) continue;   // the board reads PNM only
        PnmImage    img;
        std::string err;
        if (!img.load(dir + "/" + name, &err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 2;
        }
        ++images;
        GrayImage src;
        src.data = img.px.data();
        src.width = img.width;
        src.height = img.height;
        src.stride = img.width;
        bench.runScaled(name.c_str(), src, expect, scales.data(), scales.size(), canvas.data(),
                        static_cast<uint16_t>(frame), repeats, printLine, nullptr);
    }
    if (images == 0) {
        std::fprintf(stderr, "no PGM/PPM images listed in %s/expected.txt\n", dir.c_str());
        return 2;
    }
    // Pictures with no code: a flat grey frame and noise (any read is false).
    bench.runEmpty(canvas.data(), static_cast<uint16_t>(frame), repeats, printLine, nullptr);
    char out[200];
    DecodeBench::formatTotals(out, sizeof out, bench.totals());
    std::printf("%s\n", out);
    return bench.totals().wrong == 0 && bench.totals().falseReads == 0 ? 0 : 1;
}
