// Host test for writeTagsJson() and formatJsonNumber() over an xTagTable:
// numbers to 6 significant digits, booleans, NaN and failed reads as null,
// unknown and undecodable names as errors, percent-decoding, JSON escaping,
// empty items, the name and count limits, and a buffer too small (0, never
// a cut-off answer).
//
// `tag_json_test --dump` prints one answer for tag_json_page_test.cjs,
// which parses it with the preview page's own code (hmi_render.js's
// tagValue(), and the page's poll() rules).
//
// g++ -std=gnu++14 -fno-exceptions -fno-rtti -Wall -Wextra -Ihmi/inc -Igui/inc -Iinc hmi/test/tag_json_test.cpp hmi/src/xTagJson.cpp hmi/src/xTagTable.cpp hmi/src/xHmi.cpp ... (see CMakeLists.txt)
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <string>
#include "xTagJson.h"
#include "xTagTable.h"

using namespace idisplay;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static float level = 123.456789f;
static float ph = NAN;
static double ec = 1.413;
static bool pumpOn = true, floatLow = false;
static int32_t count = -42;
static uint32_t big = 4000000000u;
static double tiny = 0.0000004;
static double neg = -0.5;
static bool failGetter = false;
static double odd(const void*) { return INFINITY; }

// A source whose second tag can't be read now.
struct Flaky : iTagSource {
    iTagSource& inner;
    explicit Flaky(iTagSource& i) : inner(i) {}
    int32_t find(const char* n) override { return inner.find(n); }
    bool read(int32_t h, xTagValue& v) override {
        if (failGetter && h == 1) return false;
        return inner.read(h, v);
    }
};

static const xTagTable::Entry kTags[] = {
    xTagTable::var("tank.level", level),
    xTagTable::var("probe.ph", ph),
    xTagTable::var("probe.ec", ec),
    xTagTable::var("pump.on", pumpOn),
    xTagTable::var("float.low", floatLow),
    xTagTable::var("count", count),
    xTagTable::var("big", big),
    xTagTable::var("tiny", tiny),
    xTagTable::var("neg", neg),
    xTagTable::get("odd", odd, nullptr),
    xTagTable::var("we\"ird\\name", level),
    xTagTable::var("a b/c", count),
};
static xTagTable tags(kTags, sizeof kTags / sizeof kTags[0]);

static std::string json(iTagSource& s, const char* names, size_t cap = 2048) {
    static char buf[4096];
    const size_t n = writeTagsJson(s, names, buf, cap);
    return n ? std::string(buf, n) : std::string();
}
static std::string num(double v) {
    char b[32];
    const size_t n = formatJsonNumber(v, b, sizeof b);
    return n ? std::string(b, n) : std::string("<none>");
}

int main(int argc, char** argv) {
    if (argc > 1 && strcmp(argv[1], "--dump") == 0) {
        printf("%s\n", json(tags, "tank.level,probe.ph,probe.ec,pump.on,float.low,count,nope,odd,we%22ird%5Cname,a%20b%2Fc").c_str());
        return 0;
    }

    printf("formatJsonNumber\n");
    check(num(123.456789) == "123.457", "6 significant digits");
    check(num(72.46) == "72.46", "no trailing zeros");
    check(num(1.413) == "1.413", "1.413");
    check(num(0) == "0" && num(-0.0) == "0", "zero, and never -0");
    check(num(-0.5) == "-0.5", "negative");
    check(num(4000000000.0) == "4000000000", "large integers whole");
    check(num(0.0000004) == "0", "under 1e-6: 0 (formatNumber's 6 decimals)");
    check(num(0.00123456) == "0.001235", "small: 6 decimals at most");
    check(num(NAN) == "null" && num(INFINITY) == "null" && num(1e15) == "null", "NaN, infinity, too big: null");
    char b4[4];
    check(formatJsonNumber(1.5, b4, sizeof b4) == 3 && strcmp(b4, "1.5") == 0, "fits exactly");
    check(formatJsonNumber(12.25, b4, sizeof b4) == 0, "doesn't fit: 0");

    printf("writeTagsJson\n");
    check(json(tags, "tank.level,pump.on") ==
          "{\"tags\":[{\"name\":\"tank.level\",\"value\":123.457},{\"name\":\"pump.on\",\"value\":true}]}",
          "numbers and booleans");
    check(json(tags, "float.low,count,big") ==
          "{\"tags\":[{\"name\":\"float.low\",\"value\":false},{\"name\":\"count\",\"value\":-42},"
          "{\"name\":\"big\",\"value\":4000000000}]}", "false, negative and unsigned integers");
    check(json(tags, "probe.ph,odd") ==
          "{\"tags\":[{\"name\":\"probe.ph\",\"value\":null},{\"name\":\"odd\",\"value\":null}]}",
          "NaN and infinity: null (the page shows --)");
    check(json(tags, "nope") == "{\"tags\":[{\"name\":\"nope\",\"error\":\"not found\"}]}", "unknown: error");
    check(json(tags, "") == "{\"tags\":[]}" && json(tags, nullptr) == "{\"tags\":[]}", "no names: an empty list");
    check(json(tags, "tank.level,,count,") ==
          "{\"tags\":[{\"name\":\"tank.level\",\"value\":123.457},{\"name\":\"count\",\"value\":-42}]}",
          "empty items skipped");
    check(json(tags, "a%20b%2Fc") == "{\"tags\":[{\"name\":\"a b/c\",\"value\":-42}]}", "percent-decoded");
    check(json(tags, "we%22ird%5Cname") == "{\"tags\":[{\"name\":\"we\\\"ird\\\\name\",\"value\":123.457}]}",
          "quotes and backslashes escaped");
    check(json(tags, "bad%2") == "{\"tags\":[{\"name\":\"bad%2\",\"error\":\"not found\"}]}",
          "a broken escape: not found, named as it came");
    check(json(tags, "x%01y") == "{\"tags\":[{\"name\":\"x\\u0001y\",\"error\":\"not found\"}]}",
          "control characters escaped");
    std::string longName(kTagJsonMaxName + 1, 'a');
    check(json(tags, longName.c_str()).find("\"error\":\"not found\"") != std::string::npos, "too long a name: not found");

    Flaky flaky(tags);
    failGetter = true;
    check(json(flaky, "tank.level,probe.ph") ==
          "{\"tags\":[{\"name\":\"tank.level\",\"value\":123.457},{\"name\":\"probe.ph\",\"value\":null}]}",
          "a read that fails: null, not an error");
    failGetter = false;

    // Limits.
    std::string many;
    for (int i = 0; i < 70; ++i) { if (i) many += ','; many += "count"; }
    const std::string all = json(tags, many.c_str(), 4096);
    size_t entries = 0;
    for (size_t p = all.find("\"name\""); p != std::string::npos; p = all.find("\"name\"", p + 1)) ++entries;
    check(entries == kTagJsonMaxNames, "at most 64 answered");
    const std::string full = json(tags, "tank.level,pump.on");
    check(json(tags, "tank.level,pump.on", full.size() + 1) == full, "fits exactly");
    char small[16];
    memset(small, 'x', sizeof small);
    check(writeTagsJson(tags, "tank.level", small, sizeof small) == 0 && small[0] == 0,
          "too small: 0 and an empty string, never a cut-off answer");
    check(writeTagsJson(tags, "tank.level", nullptr, 100) == 0, "no buffer: 0");

    printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
