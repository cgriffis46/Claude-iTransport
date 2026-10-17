/*
 * hmi_test.cpp
 *
 * Host test for xHmi: the example HMI (hmi/examples/plant.json, turned
 * into tables by hmi_gen.py at build time) drawn on a fake 20x4 text
 * surface from a fake tag source; the number formatting; missing tags
 * and failed reads; keys moving between screens, through xGui and its
 * one-slot queue (hw/freertos/test/stub); and xGuiTicker.
 *
 *   hmi_test --dump   prints the example drawn with 300 sets of values as
 *                     JSON, for hmi_render_test.cjs to draw the same with
 *                     the browser preview's code and compare.
 *
 * GEN is hmi_gen.py's output (python3 hmi_gen.py plant.json --samples
 * --out-dir $GEN), ID the iDisplay folder:
 *
 *   g++ -std=c++17 -Wall -Wextra -I$GEN -I$ID/hw/freertos/test/stub -I$ID/hw/freertos/inc \
 *       -I$ID/inc -I$ID/gui/inc -I$ID/hmi/inc hmi_test.cpp $GEN/plant_hmi.cpp $ID/hmi/src/xHmi.cpp \
 *       $ID/hw/freertos/src/xGui.cpp $ID/gui/src/xTime.cpp $ID/gui/src/xGuiCore.cpp $ID/gui/src/xButton.cpp \
 *       $ID/src/iTextSurface.cpp -o hmi_test
 */

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "xHmi.h"
#include "xGui.h"
#include "plant_hmi.h"
#include "plant_hmi_samples.h"

using namespace idisplay;

uint32_t g_tick = 0;
uint32_t g_slept = 0;
std::vector<uint32_t> g_delays;
int g_threadsCreated = 0;
uint32_t g_lastStackSize = 0;
bool g_failQueueNew = false;
bool g_failTimerNew = false;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

class FakeText : public iTextSurface {
public:
    FakeText(uint8_t cols, uint8_t rows) : iTextSurface(cols, rows), cells(cols * rows, ' ') {}
    void clear() override { std::fill(cells.begin(), cells.end(), ' '); homeCursor(); }
    std::string row(uint8_t r) const { return std::string(cells.begin() + r * cols(), cells.begin() + (r + 1) * cols()); }
protected:
    void drawCell(uint8_t c, uint8_t r, char ch, bool) override { cells[r * cols() + c] = ch; }
private:
    std::vector<char> cells;
};

class FakeDisplay : public iDisplayDevice {
public:
    FakeDisplay(uint8_t cols, uint8_t rows) : surface(cols, rows) {}
    iTextSurface& text() override { return surface; }
    void requestFlush() override { ++flushes; }
    void main(uint32_t) override {}
    bool idle() const override { return true; }
    bool failed() const override { return false; }
    FakeText surface;
    int flushes = 0;
};

// Tags by name, each present or not, a bool or a number; reads can be
// made to fail. Counts the calls, to see that a missing tag is looked
// for again and a found one isn't.
class FakeTags : public iTagSource {
public:
    struct Tag { std::string name; bool present; bool isBool; double value; };
    std::vector<Tag> tags;
    bool failReads = false;
    int finds = 0, reads = 0;

    void set(const char* name, double v, bool isBool = false) {
        for (Tag& t : tags) if (t.name == name) { t.present = true; t.isBool = isBool; t.value = v; return; }
        tags.push_back(Tag{name, true, isBool, v});
    }
    void remove(const char* name) { for (Tag& t : tags) if (t.name == name) t.present = false; }
    void loadSamples() {
        for (const plant_hmi_sample* s = plant_hmi_samples; s->tag; ++s) set(s->tag, s->value, s->isBool);
    }
    int32_t find(const char* name) override {
        ++finds;
        for (size_t i = 0; i < tags.size(); ++i) if (tags[i].name == name && tags[i].present) return (int32_t)i;
        return -1;
    }
    bool read(int32_t h, xTagValue& out) override {
        ++reads;
        if (failReads || h < 0 || (size_t)h >= tags.size() || !tags[h].present) return false;
        out = tags[h].isBool ? xTagValue::boolean(tags[h].value != 0) : xTagValue::num(tags[h].value);
        return true;
    }
};

struct NullNav : public xNavigator {
    void show(xScreen&) override {}
    void push(xScreen&) override {}
    void pop() override {}
    void home() override {}
} nav;

static std::vector<std::string> draw(xHmi& hmi) {
    FakeText t(20, 4);
    t.clear();
    hmi.render(t);
    std::vector<std::string> rows;
    for (uint8_t r = 0; r < 4; ++r) rows.push_back(t.row(r));
    return rows;
}

static bool rowsAre(const std::vector<std::string>& got, const char* const want[4]) {
    bool ok = true;
    for (int r = 0; r < 4; ++r) {
        if (got[r] != want[r]) {
            std::printf("        row %d: \"%s\"\n             want \"%s\"\n", r, got[r].c_str(), want[r]);
            ok = false;
        }
    }
    return ok;
}

static std::string fmt(double v, uint8_t d) {
    char buf[24];
    const size_t n = xHmi::formatNumber(v, d, buf, sizeof buf);
    if (n == xHmi::kTooLong) return "<long>";
    return buf;
}

static void format() {
    std::printf("number formatting\n");
    check(fmt(72.46, 1) == "72.5" && fmt(0, 0) == "0" && fmt(0, 2) == "0.00", "72.46 -> 72.5, 0, 0.00");
    check(fmt(0.05, 2) == "0.05" && fmt(5, 3) == "5.000", "leading zero kept, trailing zeros to the decimals");
    check(fmt(2.5, 0) == "3" && fmt(-2.5, 0) == "-3" && fmt(0.125, 2) == "0.13", "halves away from zero");
    check(fmt(-0.04, 1) == "0.0" && fmt(-0.4, 0) == "0", "never \"-0.0\"");
    check(fmt(-1234.5, 1) == "-1234.5", "negative");
    check(fmt(NAN, 1) == "--" && fmt(INFINITY, 0) == "--" && fmt(-INFINITY, 0) == "--", "NaN and the infinities: --");
    check(fmt(999999999999999.0, 0) == "999999999999999" && fmt(1e15, 0) == "<long>" && fmt(1e14, 1) == "<long>",
          "up to 1e15 once scaled; beyond, too long");
    check(fmt(1.5, 9) == "1.500000", "decimals capped at 6");
    char small[4];
    check(xHmi::formatNumber(1234, 0, small, sizeof small) == xHmi::kTooLong, "a buffer too small: too long, not overrun");
}

static void screens() {
    std::printf("the example's screens, with its samples\n");
    FakeTags tags;
    tags.loadSamples();
    xHmi hmi(plant_hmi, tags);
    hmi.onEnter(nav);
    check(plant_hmi.cols == 20 && plant_hmi.rows == 4 && plant_hmi.screenCount == 3 && plant_hmi.refreshMs == 500,
          "plant.json: 20x4, three screens, 500 ms");
    check(hmi.missingCount() == 0, "every tag found");

    const char* home[4] = {
        "Tank           18:45",
        "Level    72.5 %     ",
        "Temp     18.3\x7F" "C     ",
        "Press   -0.04 bar   " };
    check(rowsAre(draw(hmi), home), "home: time, values with units, a degree sign");

    hmi.onKey(xKey::Down, xKeyAction::Pressed, nav);
    check(hmi.current() == 1, "Down: pumps");
    const char* pumps[4] = {
        "Pump  State  rpm   A",
        "1     RUN   1480 6.3",
        "2     STOP     0 0.0",
        "                    " };
    check(rowsAre(draw(hmi), pumps), "pumps: states and right-aligned numbers in columns");

    hmi.onKey(xKey::Down, xKeyAction::Pressed, nav);
    check(hmi.current() == 2, "Down: alarms");
    const char* alarms[4] = {
        "Alarms      18:45:30",
        "Active  2           ",
        "High level  ok      ",
        "                    " };
    check(rowsAre(draw(hmi), alarms), "alarms: HH:MM:SS, a value left-aligned, a state");

    hmi.onKey(xKey::Right, xKeyAction::Pressed, nav);
    check(hmi.current() == 2, "a key the screen doesn't use: stays");
    hmi.onKey(xKey::Back, xKeyAction::Held, nav);
    check(hmi.current() == 2, "only presses move (not Held)");
    hmi.onKey(xKey::Back, xKeyAction::Pressed, nav);
    check(hmi.current() == 0, "Back: home");
    check(hmi.showScreen("alarms") && hmi.current() == 2 && !hmi.showScreen("nope") && !hmi.showScreen((uint8_t)3),
          "showScreen by id; unknown ones refused");
    hmi.onEnter(nav);
    check(hmi.current() == 0, "onEnter (home): back to the first screen");
}

static void unknowns() {
    std::printf("missing tags, failed reads, odd values\n");
    FakeTags tags;
    tags.loadSamples();
    tags.remove("tank.level");
    tags.remove("sys.time");
    xHmi hmi(plant_hmi, tags);
    hmi.onEnter(nav);
    check(hmi.missingCount() == 2 && std::strcmp(hmi.missing(0), "sys.time") == 0 &&
          std::strcmp(hmi.missing(1), "tank.level") == 0 && hmi.missing(2) == nullptr, "two missing, by name");
    std::vector<std::string> rows = draw(hmi);
    check(rows[0] == "Tank           --:--" && rows[1] == "Level      -- %     ", "a missing tag: dashes, the unit kept");

    const int finds = tags.finds;
    draw(hmi);
    check(tags.finds == finds + 2, "missing tags are looked for again on each redraw (and only they)");
    tags.set("tank.level", 50);
    rows = draw(hmi);
    check(rows[1] == "Level    50.0 %     " && hmi.missingCount() == 1, "a tag that turns up later is used");

    tags.set("tank.level", 123456.7);
    tags.set("tank.temp", NAN);
    tags.set("line.pressure", 1, true);
    rows = draw(hmi);
    check(rows[1] == "Level   ##### %     ", "too long for its width: #####");
    check(rows[2] == "Temp       --\x7F" "C     ", "NaN: --");
    check(rows[3] == "Press       1 bar   ", "a bool as a value: 1");

    tags.set("sys.time", -5);
    rows = draw(hmi);
    check(rows[0] == "Tank           --:--", "negative seconds: dashes");
    tags.set("sys.time", 1760659200.0 + 3600 * 13 + 61);       // Unix time: 2025-10-17 00:00 UTC + 13:01:01
    rows = draw(hmi);
    check(rows[0] == "Tank           13:01", "Unix seconds: the time of day");

    hmi.showScreen("pumps");
    tags.set("pump1.run", 2);                                    // a number as a state
    tags.set("pump2.run", NAN);
    rows = draw(hmi);
    check(rows[1].substr(6, 4) == "RUN " && rows[2].substr(6, 4) == "STOP", "states from numbers: non-zero on, NaN off");
    tags.remove("pump1.run");
    hmi.rebind();
    rows = draw(hmi);
    check(rows[1].substr(6, 4) == "--  ", "an unknown state: --, padded");

    tags.failReads = true;
    rows = draw(hmi);
    check(rows[1].substr(11, 5) == "   --" && rows[2].substr(6, 4) == "--  ", "every read failing: dashes everywhere, no crash");
}

static void throughGui() {
    std::printf("as xGui's home screen, with xGuiTicker\n");
    FakeTags tags;
    tags.loadSamples();
    xHmi hmi(plant_hmi, tags);
    FakeDisplay display(20, 4);
    xGui gui(display, hmi);
    check(gui.start(), "gui started");
    gui.begin();
    check(display.surface.row(0) == "Tank           18:45", "begin: home drawn");

    xGuiTicker ticker(gui, plant_hmi.refreshMs);
    check(ticker.start() && ticker.timer()->period == 500 && ticker.timer()->type == osTimerPeriodic, "ticker: a 500 ms periodic timer");
    tags.set("sys.time", 67530 + 60);
    stubTimerFire(ticker.timer());
    check(!ticker.tick(), "a second tick while the first waits: dropped (one slot)");
    check(gui.runOnce(0) && display.surface.row(0) == "Tank           18:46", "the refresh redraws with the new value");

    check(gui.post(xGuiEvent::keyEvent(xKey::Down, xKeyAction::Pressed)), "Down posted");
    check(gui.runOnce(0) && hmi.current() == 1 && display.surface.row(0) == "Pump  State  rpm   A", "the GUI task moves to pumps");
    check(gui.post(xGuiEvent::home()) && gui.runOnce(0) && hmi.current() == 0, "Home: back to the first screen");
}

// --dump: the example drawn with many sets of values, as JSON.
static uint32_t rng = 12345;
static uint32_t next() { rng = rng * 1664525u + 1013904223u; return rng >> 8; }

static void jsonString(const std::string& s) {
    std::putchar('"');
    for (char c : s) {
        if (c == '"' || c == '\\') std::printf("\\%c", c);
        else if ((unsigned char)c < 0x20 || (unsigned char)c >= 0x7F) std::printf("\\u%04x", (unsigned char)c);
        else std::putchar(c);
    }
    std::putchar('"');
}

static double randomValue() {
    switch (next() % 11) {
    case 10: return -(double)(next() % 100) / 10000;                                 // rounds to "-0"?
    case 0: return NAN;
    case 1: return (double)(int32_t)(next() % 2000001) - 1000000;                  // integers
    case 2: return ((double)(next() % 20001) - 10000) / 10 + 0.05;                   // halves at 1 place
    case 3: return ((double)(next() % 200001) - 100000) / 100 + 0.005;               // halves at 2 places
    case 4: return (double)(next() % 86400) + (next() % 4) * 86400.0;                // times
    case 5: return -(double)(next() % 100);
    case 6: return ((double)(next() % 1000000)) * 1e9;                               // too big
    case 7: return (double)(next() % 100) / 1000;                                    // small
    default: return ((double)next() / 65536.0 - 128) * ((next() % 5) + 1);
    }
}

static void dump() {
    FakeTags tags;
    xHmi hmi(plant_hmi, tags);
    std::printf("{\"cases\":[");
    for (int c = 0; c < 300; ++c) {
        tags.tags.clear();
        if (c == 0) tags.loadSamples();
        else {
            for (uint16_t i = 0; i < plant_hmi.tagCount; ++i) {
                const uint32_t pick = next() % 8;
                if (pick == 0) continue;                                             // missing
                if (pick == 1) tags.set(plant_hmi.tags[i], next() % 2, true);
                else tags.set(plant_hmi.tags[i], randomValue());
            }
        }
        hmi.rebind();
        std::printf("%s{\"values\":{", c ? "," : "");
        bool first = true;
        for (const FakeTags::Tag& t : tags.tags) {
            if (!t.present) continue;
            std::printf("%s", first ? "" : ",");
            first = false;
            jsonString(t.name);
            if (t.isBool) std::printf(":%s", t.value != 0 ? "true" : "false");
            else if (std::isnan(t.value)) std::printf(":null");
            else std::printf(":%.17g", t.value);
        }
        std::printf("},\"screens\":[");
        for (uint8_t s = 0; s < plant_hmi.screenCount; ++s) {
            hmi.showScreen(s);
            std::vector<std::string> rows = draw(hmi);
            std::printf("%s[", s ? "," : "");
            for (size_t r = 0; r < rows.size(); ++r) { if (r) std::putchar(','); jsonString(rows[r]); }
            std::printf("]");
        }
        std::printf("]}");
    }
    std::printf("]}\n");
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--dump") == 0) { dump(); return 0; }
    format();
    screens();
    unknowns();
    throughGui();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
