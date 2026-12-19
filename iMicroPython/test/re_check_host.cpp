// re_check_host: regex cases run by MicroPython's re as iMicroPython builds
// it (the {m,n} rewrite, re1.5 with 16-bit jumps, the step budget), for
// test/re_check.py to compare with CPython's re.
//
//   re_check_host cases.txt     # a case a line: pattern TAB subject
//
// The cases reach the program (test/programs/re_check.py) through the
// barcode module: the pattern as a code's format, the subject as its text.
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "MpRunner.h"
#include "programs_mpy.h"

extern "C" const char* __asan_default_options() { return "detect_stack_use_after_return=0"; }

namespace {

struct Cases : upy::iCodeSource {
    std::vector<std::pair<std::string, std::string>> cases;
    size_t at = 0;
    bool next(upy::Code& out, uint32_t) override {
        if (at >= cases.size()) return false;
        const auto& c = cases[at++];
        out.token = uint32_t(at);
        out.format = c.first.c_str();
        out.text = c.second.data();
        out.len = c.second.size();
        return true;
    }
    bool accept(uint32_t, const char*) override { return false; }
};

alignas(16) uint8_t g_heap[512 * 1024];

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: re_check_host cases.txt\n");
        return 2;
    }
    Cases cases;
    std::ifstream in(argv[1]);
    std::string line;
    while (std::getline(in, line)) {
        size_t tab = line.find('\t');
        if (tab == std::string::npos) continue;
        cases.cases.emplace_back(line.substr(0, tab), line.substr(tab + 1));
    }
    upy::Config c;
    c.codes = &cases;
    c.nowMs = [](void*) -> uint32_t {
        using namespace std::chrono;
        return uint32_t(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
    };
    c.sleepMs = [](void*, uint32_t) {};
    c.print = [](void*, const char* s, size_t n) { std::fwrite(s, 1, n, stdout); };
    c.fatal = [](void*, const char* what) { std::fprintf(stderr, "FATAL %s\n", what); std::abort(); };
    upy::Runner r(c);
    upy::Result res = r.run(mpy_re_check, sizeof mpy_re_check, g_heap, sizeof g_heap,
                            __builtin_frame_address(0), 256 * 1024);
    if (res != upy::Result::Done) {
        std::fprintf(stderr, "program: %s\n%s\n", upy::resultName(res), r.lastError());
        return 1;
    }
    return 0;
}
