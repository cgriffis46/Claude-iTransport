/*
 * hmi_test.cpp
 *
 * Host test for xHmi: the example HMI (hmi/examples/plant.json, turned
 * into tables by hmi_gen.py at build time) drawn on a fake 20x4 text
 * surface from a fake tag source; the number formatting; missing tags
 * and failed reads; keys moving between screens, through xGui and its
 * one-slot queue (hw/freertos/test/stub); and xGuiTicker.
 *
 *   hmi_test --dump   prints the example drawn with 600 sets of values, and a key
 *                     script run on each, as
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

// What was drawn: characters, which cells are inverse, and where the
// edit cursor is (-1: none).
class FakeText : public iTextSurface {
public:
    FakeText(uint8_t cols, uint8_t rows) : iTextSurface(cols, rows), cells(cols * rows, ' '), inv(cols * rows, '0') {}
    void clear() override {
        std::fill(cells.begin(), cells.end(), ' ');
        std::fill(inv.begin(), inv.end(), '0');
        editCol = editRow = -1;
        homeCursor();
    }
    std::string row(uint8_t r) const { return std::string(cells.begin() + r * cols(), cells.begin() + (r + 1) * cols()); }
    std::string invRow(uint8_t r) const { return std::string(inv.begin() + r * cols(), inv.begin() + (r + 1) * cols()); }
    void showEditCursor(uint8_t c, uint8_t r) override { editCol = c; editRow = r; }
    int editCol = -1, editRow = -1;
protected:
    void drawCell(uint8_t c, uint8_t r, char ch, bool inverse) override {
        cells[r * cols() + c] = ch;
        inv[r * cols() + c] = inverse ? '1' : '0';
    }
private:
    std::vector<char> cells, inv;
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
    struct Tag { std::string name; bool present; bool isBool; double value; bool readOnly; };
    std::vector<Tag> tags;
    bool failReads = false;
    int finds = 0, reads = 0, writes = 0;

    void set(const char* name, double v, bool isBool = false) {
        for (Tag& t : tags) if (t.name == name) { t.present = true; t.isBool = isBool; t.value = v; return; }
        tags.push_back(Tag{name, true, isBool, v, false});
    }
    Tag* get(const char* name) { for (Tag& t : tags) if (t.name == name) return &t; return nullptr; }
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
    // Takes the value, as a bool or a number, unless the tag is read-only
    // or gone. (A bool tag written a number keeps being a bool.)
    bool write(int32_t h, const xTagValue& v) override {
        ++writes;
        if (h < 0 || (size_t)h >= tags.size() || !tags[h].present || tags[h].readOnly) return false;
        if (v.kind == xTagValue::Kind::None) return false;
        tags[h].isBool = v.kind == xTagValue::Kind::Bool;
        tags[h].value = v.kind == xTagValue::Kind::Bool ? (v.b ? 1 : 0) : v.number;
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
    check(plant_hmi.cols == 20 && plant_hmi.rows == 4 && plant_hmi.screenCount == 4 && plant_hmi.refreshMs == 500 &&
          plant_hmi.editTimeoutMs == 30000 && plant_hmi.unlockTimeoutMs == 120000,
          "plant.json: 20x4, four screens, 500 ms, the default timeouts");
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
    check(hmi.showScreen("alarms") && hmi.current() == 2 && !hmi.showScreen("nope") && !hmi.showScreen((uint8_t)4),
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

// A 20 character row from (column, text) parts.
static std::string R(std::initializer_list<std::pair<int, const char*>> parts) {
    std::string r(20, ' ');
    for (const auto& p : parts)
        for (int i = 0; p.second[i]; ++i) if (p.first + i < 20) r[(size_t)(p.first + i)] = p.second[i];
    return r;
}
static std::string inv(int from, int to, int row, int onRow) {   // '1' over from..to on row onRow
    std::string r(20, '0');
    if (row == onRow) for (int c = from; c <= to; ++c) r[(size_t)c] = '1';
    return r;
}

struct Audit { int calls = 0; std::string tag; xTagValue before, after; bool written = false; xHmiLevel level = xHmiLevel::None; };
static void audited(const char* tag, const xTagValue& b, const xTagValue& a, bool ok, xHmiLevel l, void* ctx) {
    Audit& au = *static_cast<Audit*>(ctx);
    ++au.calls; au.tag = tag; au.before = b; au.after = a; au.written = ok; au.level = l;
}

static void key(xHmi& h, xKey k, int times = 1) { for (int i = 0; i < times; ++i) h.onKey(k, xKeyAction::Pressed, nav); }
static void refresh(xHmi& h, int times = 1) { for (int i = 0; i < times; ++i) h.onRefresh(0); }
static void pin(xHmi& h, const char* digits) {      // Up to each digit, Enter
    for (int i = 0; digits[i]; ++i) { key(h, xKey::Up, digits[i] - '0'); key(h, xKey::Enter); }
}
static FakeText shot(xHmi& h) {
    FakeText t(20, 4);
    t.clear();
    h.render(t);
    return t;
}

static void editing() {
    std::printf("editable fields: pick, PIN, edit, confirm, write\n");
    FakeTags tags;
    tags.loadSamples();
    xHmi hmi(plant_hmi, tags);
    Audit au;
    hmi.setAudit(audited, &au);
    check(hmi.setPin(xHmiLevel::Operator, plant_hmi_pin_operator) && hmi.setPin(xHmiLevel::Engineer, plant_hmi_pin_engineer),
          "the sample PINs set");
    check(!hmi.setPin(xHmiLevel::Operator, "12a4") && !hmi.setPin(xHmiLevel::Operator, "123") &&
          !hmi.setPin(xHmiLevel::Operator, "12345") && !hmi.setPin(xHmiLevel::None, "1234"),
          "a PIN must be 4 digits, for a real level");
    hmi.setPin(xHmiLevel::Operator, plant_hmi_pin_operator);
    hmi.onEnter(nav);
    hmi.showScreen("settings");
    FakeText t = shot(hmi);
    check(t.row(0) == R({{0, "Setpoint"}, {10, " 75.0"}, {15, " %"}}) && t.row(1) == R({{0, "Pump 1"}, {10, "AUTO"}, {15, "ON"}}) &&
          t.row(2) == R({{0, "High alarm"}, {12, " 90"}, {15, " %"}}) && t.row(3) == R({{0, "Enter: edit"}}) && t.editCol == -1,
          "settings: a value, a choice, a state and a value, none picked");

    key(hmi, xKey::Enter);
    t = shot(hmi);
    check(hmi.mode() == xHmi::Mode::Pick && t.invRow(0) == inv(10, 14, 0, 0) && t.row(3) == R({{0, "Level setpoint"}}) &&
          t.editCol == 10 && t.editRow == 0, "Enter: the first field picked (inverse, cursor, label on the last row)");
    key(hmi, xKey::Up);
    check(hmi.mode() == xHmi::Mode::Pick && shot(hmi).editCol == 10, "Up at the first field: stays");
    key(hmi, xKey::Down, 3);
    t = shot(hmi);
    check(t.invRow(2) == inv(12, 14, 2, 2) && t.row(3) == R({{0, "High alarm limit"}}), "Down three times: the last field");
    key(hmi, xKey::Down);
    check(shot(hmi).editRow == 2, "Down at the last: stays");
    key(hmi, xKey::Up, 3);

    // Operator field: PIN first.
    key(hmi, xKey::Enter);
    t = shot(hmi);
    check(hmi.mode() == xHmi::Mode::Pin && t.row(0) == R({{0, "PIN, operator"}}) && t.row(1) == R({{0, "0___"}}) &&
          t.invRow(1) == inv(0, 0, 1, 1) && t.editCol == 0 && t.editRow == 1, "a level: the PIN screen");
    key(hmi, xKey::Up, 3); key(hmi, xKey::Enter); key(hmi, xKey::Down);
    t = shot(hmi);
    check(t.row(1) == R({{0, "*9__"}}) && t.editCol == 1, "a digit taken shows *, Down wraps 0 to 9");
    key(hmi, xKey::Back);
    check(hmi.mode() == xHmi::Mode::Pin && shot(hmi).editCol == 0, "Back a digit");
    key(hmi, xKey::Back);
    check(hmi.mode() == xHmi::Mode::Pick, "Back at the first digit: back to picking");
    key(hmi, xKey::Enter);
    pin(hmi, "0000");
    t = shot(hmi);
    check(hmi.mode() == xHmi::Mode::Pick && hmi.message() && std::strcmp(hmi.message(), "Wrong PIN") == 0 &&
          t.row(3) == R({{0, "Wrong PIN"}}) && t.invRow(3) == std::string(20, '1'), "a wrong PIN: said, inverse on the last row");
    key(hmi, xKey::Down);
    check(hmi.message() == nullptr && shot(hmi).editRow == 0, "a key only clears the message");
    key(hmi, xKey::Enter);
    pin(hmi, "1111");
    t = shot(hmi);
    check(hmi.mode() == xHmi::Mode::Edit && hmi.unlocked() == xHmiLevel::Operator, "the operator PIN: unlocked, editing");
    check(t.row(0) == R({{0, "Setpoint"}, {10, " 75.0"}, {15, " %"}}) && t.invRow(0) == inv(10, 14, 0, 0) &&
          t.row(3) == R({{0, "Edit: Level setpoint"}}) && t.editCol == 14, "editing: the value inverse, the cursor at its end");

    key(hmi, xKey::Up, 3);
    check(shot(hmi).row(0) == R({{0, "Setpoint"}, {10, " 75.3"}, {15, " %"}}), "Up three steps of 0.1");
    check(tags.get("tank.setpoint")->value == 75.0 && tags.writes == 0, "nothing written while editing");
    tags.set("tank.setpoint", 60);
    check(shot(hmi).row(0).substr(10, 5) == " 75.3", "the tag changing meanwhile doesn't touch the edit");
    tags.set("tank.setpoint", 75);
    key(hmi, xKey::Enter);
    t = shot(hmi);
    check(hmi.mode() == xHmi::Mode::Confirm && t.row(0) == R({{0, "Level setpoint"}}) && t.row(1) == R({{0, "Write 75.3 %?"}}) &&
          t.row(2) == R({{0, "was 75.0 %"}}) && t.row(3) == R({{0, ">No  Yes"}}) && t.invRow(3) == inv(1, 2, 3, 3) &&
          t.editCol == 1 && t.editRow == 3, "Enter: Write 75.3 %? with No picked");
    key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Edit && tags.writes == 0, "No: back to the edit, nothing written");
    key(hmi, xKey::Enter); key(hmi, xKey::Down);
    t = shot(hmi);
    check(t.row(3) == R({{0, " No >Yes"}}) && t.invRow(3) == inv(5, 7, 3, 3) && t.editCol == 5, "Down: Yes picked (marker, inverse, cursor)");
    key(hmi, xKey::Back);
    check(hmi.mode() == xHmi::Mode::Edit, "Back: the edit again");
    key(hmi, xKey::Enter); key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(tags.get("tank.setpoint")->value == 75.3 && hmi.mode() == xHmi::Mode::Pick && std::strcmp(hmi.message(), "Written") == 0,
          "Yes: 75.3 written (75.3, not 0 + 753 x 0.1 = 75.30000000000001), \"Written\"");
    check(au.calls == 1 && au.tag == "tank.setpoint" && au.before.number == 75 && au.after.number == 75.3 && au.written &&
          au.level == xHmiLevel::Operator, "the audit: tag, before, after, written, by the operator level");
    refresh(hmi, 4);
    check(hmi.message() == nullptr, "the message goes after 2 s of refreshes");

    // Auto-repeat: ten steps at a time after ten repeats; limits.
    key(hmi, xKey::Enter);
    hmi.onKey(xKey::Up, xKeyAction::Pressed, nav);
    for (int i = 0; i < 12; ++i) hmi.onKey(xKey::Up, xKeyAction::Repeat, nav);
    check(shot(hmi).row(0).substr(10, 5) == " 79.3", "a press and 12 repeats: 1 + 9 + 3 x 10 steps = +4.0");
    for (int i = 0; i < 30; ++i) hmi.onKey(xKey::Up, xKeyAction::Repeat, nav);
    check(shot(hmi).row(0).substr(10, 5) == "100.0", "stops at max");
    hmi.onKey(xKey::Down, xKeyAction::Held, nav);
    check(shot(hmi).row(0).substr(10, 5) == "100.0", "Held doesn't step");
    key(hmi, xKey::Back);
    check(hmi.mode() == xHmi::Mode::Pick && tags.get("tank.setpoint")->value == 75.3, "Back drops the edit");
    tags.set("tank.setpoint", 150);
    key(hmi, xKey::Enter);
    check(shot(hmi).row(0).substr(10, 5) == "100.0", "a tag above max: the edit starts at max");
    key(hmi, xKey::Down, 1100);
    check(shot(hmi).row(0).substr(10, 5) == "  0.0", "and stops at min");
    key(hmi, xKey::Back);
    tags.set("tank.setpoint", 75.3);
    key(hmi, xKey::Enter); key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Pick && hmi.message() == nullptr && tags.writes == 1, "Enter on an unchanged value: no question, no write");
    tags.set("tank.setpoint", 33.36);
    key(hmi, xKey::Enter); key(hmi, xKey::Up); key(hmi, xKey::Enter); key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(tags.get("tank.setpoint")->value == 33.5, "33.36 starts on the nearest step (33.4); one Up writes 33.5");
    refresh(hmi, 4);                                    // the message goes

    // The choice (operator, unlocked already) and the state (no level).
    key(hmi, xKey::Down);
    key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Edit, "the choice: no PIN asked again while unlocked");
    key(hmi, xKey::Up);
    check(shot(hmi).row(1).substr(10, 4) == "AUTO", "Up at the first choice: stays");
    key(hmi, xKey::Down);
    t = shot(hmi);
    check(t.row(1).substr(10, 4) == "HAND" && t.editCol == 13 && t.editRow == 1, "Down: HAND, the cursor at its end");
    key(hmi, xKey::Enter);
    check(shot(hmi).row(1) == R({{0, "Write HAND?"}}), "Write HAND?");
    key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(tags.get("pump1.mode")->value == 1 && !tags.get("pump1.mode")->isBool, "the choice's value (1) written");
    refresh(hmi, 4);                                    // the message goes
    key(hmi, xKey::Down); key(hmi, xKey::Enter);
    hmi.onKey(xKey::Up, xKeyAction::Repeat, nav);
    check(shot(hmi).row(1).substr(15, 3) == "ON ", "a state doesn't flip on auto-repeat");
    key(hmi, xKey::Up);
    check(shot(hmi).row(1).substr(15, 3) == "OFF", "Up flips it");
    key(hmi, xKey::Enter); key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(tags.get("pump1.enable")->isBool && tags.get("pump1.enable")->value == 0 && au.level == xHmiLevel::Operator,
          "false written as a bool");
    refresh(hmi, 4);                                    // the message goes

    // Engineer field: the operator unlock isn't enough.
    key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Pin && shot(hmi).row(0) == R({{0, "PIN, engineer"}}), "an engineer field asks again");
    pin(hmi, "1111");
    check(std::strcmp(hmi.message(), "Wrong PIN") == 0 && hmi.unlocked() == xHmiLevel::Operator, "the operator PIN won't do");
    key(hmi, xKey::Back); key(hmi, xKey::Enter);
    pin(hmi, "2222");
    check(hmi.mode() == xHmi::Mode::Edit && hmi.unlocked() == xHmiLevel::Engineer, "the engineer PIN unlocks it");
    key(hmi, xKey::Back); key(hmi, xKey::Up, 3); key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Edit, "and the operator fields with it");
    key(hmi, xKey::Back);

    // Refused, no value.
    tags.get("pump1.mode")->readOnly = true;
    key(hmi, xKey::Down); key(hmi, xKey::Enter); key(hmi, xKey::Down); key(hmi, xKey::Enter); key(hmi, xKey::Down); key(hmi, xKey::Enter);
    check(std::strcmp(hmi.message(), "Refused") == 0 && !au.written && tags.get("pump1.mode")->value == 1,
          "a write the source refuses: \"Refused\", audited as not written");
    key(hmi, xKey::Back);
    tags.remove("pump1.mode");
    hmi.rebind();
    key(hmi, xKey::Enter);
    check(std::strcmp(hmi.message(), "No value") == 0 && hmi.mode() == xHmi::Mode::Pick, "a tag that can't be read: \"No value\"");
    key(hmi, xKey::Back); key(hmi, xKey::Back);
    check(hmi.mode() == xHmi::Mode::View, "Back from picking: viewing");

    // Timeouts, counted in refreshes (500 ms).
    key(hmi, xKey::Enter); key(hmi, xKey::Enter); key(hmi, xKey::Up);
    refresh(hmi, 59);
    check(hmi.mode() == xHmi::Mode::Edit, "an edit lives 30 s without a key...");
    refresh(hmi);
    check(hmi.mode() == xHmi::Mode::View && tags.get("tank.setpoint")->value == 33.5, "...then it's dropped, unwritten");
    check(hmi.unlocked() == xHmiLevel::Engineer, "the unlock still holds at 30 s");
    refresh(hmi, 180);
    check(hmi.unlocked() == xHmiLevel::None, "and ends 2 min after the last key");

    // Lockout after three wrong PINs.
    key(hmi, xKey::Enter); key(hmi, xKey::Enter);
    pin(hmi, "0000"); key(hmi, xKey::Back);
    key(hmi, xKey::Enter); pin(hmi, "0000"); key(hmi, xKey::Back);
    key(hmi, xKey::Enter); pin(hmi, "0000");
    check(std::strcmp(hmi.message(), "Locked") == 0, "three wrong PINs: \"Locked\"");
    key(hmi, xKey::Back); key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Pick && std::strcmp(hmi.message(), "Locked") == 0, "locked: no PIN screen at all");
    key(hmi, xKey::Back);
    refresh(hmi, 120);
    check(hmi.mode() == xHmi::Mode::View, "(the pick timed out meanwhile)");
    key(hmi, xKey::Enter); key(hmi, xKey::Enter);
    check(hmi.mode() == xHmi::Mode::Pin, "60 s later the PIN can be tried again");
    key(hmi, xKey::Back); key(hmi, xKey::Back);

    // No PIN set for a level: its fields can't be edited.
    FakeTags tags2;
    tags2.loadSamples();
    xHmi bare(plant_hmi, tags2);
    bare.onEnter(nav);
    bare.showScreen("settings");
    key(bare, xKey::Enter); key(bare, xKey::Enter);
    check(bare.mode() == xHmi::Mode::Pick && std::strcmp(bare.message(), "Locked") == 0, "no PINs set: \"Locked\", never unlocked");
    key(bare, xKey::Back); key(bare, xKey::Down, 2); key(bare, xKey::Enter);
    check(bare.mode() == xHmi::Mode::Edit, "a field without a level edits without a PIN");
    bare.showScreen("home");
    check(bare.mode() == xHmi::Mode::View, "changing screen drops the edit");
    key(bare, xKey::Enter);
    check(bare.current() == 1 && bare.mode() == xHmi::Mode::View, "on a screen without fields Enter is just its key (pumps)");
    hmi.onEnter(nav);
    check(hmi.unlocked() == xHmiLevel::None && hmi.mode() == xHmi::Mode::View && hmi.current() == 0, "Home locks and resets");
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

    // An edit through the queue, timed out by the ticker.
    hmi.setPin(xHmiLevel::Operator, "1111");
    hmi.showScreen("settings");
    const xKey seq[] = {xKey::Enter, xKey::Enter, xKey::Up, xKey::Enter, xKey::Up, xKey::Enter, xKey::Up, xKey::Enter, xKey::Up, xKey::Enter, xKey::Up};
    for (xKey k : seq) { gui.post(xGuiEvent::keyEvent(k, xKeyAction::Pressed)); gui.runOnce(0); }
    check(hmi.mode() == xHmi::Mode::Edit && display.surface.row(3) == "Edit: Level setpoint", "PIN and edit through the GUI's queue");
    for (int i = 0; i < 60; ++i) { stubTimerFire(ticker.timer()); gui.runOnce(0); }
    check(hmi.mode() == xHmi::Mode::View && display.surface.row(3) == R({{0, "Enter: edit"}}), "60 ticks of 500 ms: the edit dropped, redrawn");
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

// A key script: U D E B L R press, u d auto-repeat Up/Down, H Enter held,
// r one refresh, T sixty refreshes (30 s).
static void runScript(xHmi& h, const std::string& script) {
    for (char c : script) {
        switch (c) {
        case 'U': h.onKey(xKey::Up, xKeyAction::Pressed, nav); break;
        case 'D': h.onKey(xKey::Down, xKeyAction::Pressed, nav); break;
        case 'E': h.onKey(xKey::Enter, xKeyAction::Pressed, nav); break;
        case 'B': h.onKey(xKey::Back, xKeyAction::Pressed, nav); break;
        case 'L': h.onKey(xKey::Left, xKeyAction::Pressed, nav); break;
        case 'R': h.onKey(xKey::Right, xKeyAction::Pressed, nav); break;
        case 'u': h.onKey(xKey::Up, xKeyAction::Repeat, nav); break;
        case 'd': h.onKey(xKey::Down, xKeyAction::Repeat, nav); break;
        case 'H': h.onKey(xKey::Enter, xKeyAction::Held, nav); break;
        case 'r': h.onRefresh(0); break;
        case 'T': for (int i = 0; i < 60; ++i) h.onRefresh(0); break;
        default: break;
        }
    }
}

static std::string pinScript(const char* digits) {
    std::string s;
    for (int i = 0; digits[i]; ++i) { s.append((size_t)(digits[i] - '0'), 'U'); s += 'E'; }
    return s;
}

static std::string randomScript() {
    static const char keys[] = "UUUDDDEEEBBLRuuuuddddHr";
    if (next() % 2) {
        // On purpose: pick a field, a PIN (right, wrong or none), steps,
        // then answer the question, and a few random keys after.
        std::string s = "E";
        s.append((size_t)(next() % 5), 'D');
        s += 'E';
        const uint32_t p = next() % 4;
        if (p == 0) s += pinScript(plant_hmi_pin_operator);
        else if (p == 1) s += pinScript(plant_hmi_pin_engineer);
        else if (p == 2) s += pinScript("0000");
        const int steps = (int)(next() % 30);
        for (int i = 0; i < steps; ++i) s += "UDud"[next() % 4];
        if (next() % 3 == 0) {                     // held: past ten repeats
            s += next() % 2 ? 'U' : 'D';
            s.append((size_t)(8 + next() % 8), s.back() == 'U' ? 'u' : 'd');
        }
        s += next() % 4 ? "EDE" : "EE";            // Yes, mostly; or No
        if (next() % 2) s += next() % 2 ? 'u' : 'd';   // a repeat while the message shows
        const int tail = (int)(next() % 6);
        for (int i = 0; i < tail; ++i) s += keys[next() % (sizeof keys - 1)];
        return s;
    }
    std::string s = next() % 2 ? "E" : "";
    const int n = 1 + (int)(next() % 30);
    for (int i = 0; i < n; ++i) {
        const uint32_t k = next() % 40;
        if (k == 0) s += 'T';
        else if (k == 1) s += pinScript(plant_hmi_pin_operator);
        else if (k == 2) s += pinScript(plant_hmi_pin_engineer);
        else if (k == 3) s += pinScript("0000");
        else s += keys[next() % (sizeof keys - 1)];
    }
    return s;
}

static void dumpShot(xHmi& h) {
    FakeText t(20, 4);
    t.clear();
    h.render(t);
    std::printf("{\"rows\":[");
    for (uint8_t r = 0; r < 4; ++r) { if (r) std::putchar(','); jsonString(t.row(r)); }
    std::printf("],\"inv\":[");
    for (uint8_t r = 0; r < 4; ++r) { if (r) std::putchar(','); jsonString(t.invRow(r)); }
    if (t.editCol < 0) std::printf("],\"cursor\":null}");
    else std::printf("],\"cursor\":[%d,%d]}", t.editCol, t.editRow);
}

static void dumpValues(const FakeTags& tags) {
    std::putchar('{');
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
    std::putchar('}');
}

// A value for tag i: mostly sensible for the settings screen's fields,
// often odd elsewhere.
static void randomTag(FakeTags& tags, uint16_t i) {
    const char* name = plant_hmi.tags[i];
    const uint32_t pick = next() % 8;
    if (pick == 0) return;                                                   // missing
    if (pick == 1) { tags.set(name, next() % 2, true); return; }
    if (std::strcmp(name, "pump1.mode") == 0) { tags.set(name, next() % 4); return; }           // 3: none of the choices
    if (std::strcmp(name, "tank.setpoint") == 0 && pick < 6) { tags.set(name, (double)(next() % 2401) / 20 - 10); return; }   // often halfway between steps
    if (std::strcmp(name, "alarm.limit") == 0 && pick < 6) { tags.set(name, (double)(next() % 80) + 30.25 * (next() % 2)); return; }
    tags.set(name, randomValue());
}

static void dump() {
    FakeTags tags;
    std::printf("{\"cases\":[");
    for (int c = 0; c < 600; ++c) {
        xHmi hmi(plant_hmi, tags);                  // fresh: no lockout or unlock from the last case
        hmi.setPin(xHmiLevel::Operator, plant_hmi_pin_operator);
        hmi.setPin(xHmiLevel::Engineer, plant_hmi_pin_engineer);
        tags.tags.clear();
        if (c == 0) tags.loadSamples();
        else for (uint16_t i = 0; i < plant_hmi.tagCount; ++i) randomTag(tags, i);
        hmi.onEnter(nav);
        std::printf("%s{\"values\":", c ? "," : "");
        dumpValues(tags);
        std::printf(",\"screens\":[");
        for (uint8_t s = 0; s < plant_hmi.screenCount; ++s) {
            hmi.showScreen(s);
            if (s) std::putchar(',');
            dumpShot(hmi);
        }
        // A key script, from the settings screen most of the time.
        const uint8_t start = next() % 3 ? 3 : (uint8_t)(next() % plant_hmi.screenCount);
        const std::string script = c == 0 ? "E" + pinScript(plant_hmi_pin_operator) + "UUUEDE" : randomScript();
        hmi.onEnter(nav);
        hmi.showScreen(start);
        runScript(hmi, script);
        std::printf("],\"start\":%u,\"script\":", (unsigned)start);
        jsonString(script);
        std::printf(",\"after\":");
        dumpShot(hmi);
        std::printf(",\"valuesAfter\":");
        dumpValues(tags);
        std::printf("}");
    }
    std::printf("]}\n");
}

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--dump") == 0) { dump(); return 0; }
    format();
    screens();
    unknowns();
    editing();
    throughGui();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
