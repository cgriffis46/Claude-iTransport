/*
 * cell_test.cpp
 *
 * Host test for xLabel, xCell and xCellScreen (readings from variables,
 * functions and tags) and xTagTable (variables as tags, with exact-type
 * writes), also behind xHmi. ID is the iDisplay folder:
 *
 *   g++ -std=c++17 -Wall -Wextra -I$ID/inc -I$ID/gui/inc -I$ID/hmi/inc cell_test.cpp \
 *       $ID/hmi/src/x*.cpp $ID/gui/src/x*.cpp $ID/src/[iMFx]*.cpp -o cell_test
 */

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "xCell.h"
#include "xTagTable.h"
#include "xHmi.h"

using namespace idisplay;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

class FakeText : public iTextSurface {
public:
    FakeText(uint8_t c, uint8_t r) : iTextSurface(c, r), cells(c * r, ' '), inv(c * r, '0') {}
    void clear() override { std::fill(cells.begin(), cells.end(), ' '); std::fill(inv.begin(), inv.end(), '0'); homeCursor(); }
    std::string row(uint8_t r) const { return std::string(cells.begin() + r * cols(), cells.begin() + (r + 1) * cols()); }
    std::string invRow(uint8_t r) const { return std::string(inv.begin() + r * cols(), inv.begin() + (r + 1) * cols()); }
protected:
    void drawCell(uint8_t c, uint8_t r, char ch, bool i) override { cells[r * cols() + c] = ch; inv[r * cols() + c] = i ? '1' : '0'; }
private:
    std::vector<char> cells, inv;
};

struct Nav : public xNavigator {
    void show(xScreen&) override {}
    void push(xScreen&) override {}
    void pop() override { ++pops; }
    void home() override {}
    int pops = 0;
};

// isensor's interfaces, as a sensor driver provides them (the real
// headers are isensor/inc/Thermometer.h etc.; same shape).
struct Thermometer { virtual ~Thermometer() {} virtual float getTemperature() const = 0; };
struct Barometer { virtual ~Barometer() {} virtual float getPressure() const = 0; };
struct FakeBme : Thermometer, Barometer {
    float t = 21.46f, p = 101325.0f;
    float getTemperature() const override { return t; }
    float getPressure() const override { return p; }
};

static std::string drawLabel(xLabel& l, uint8_t width) {
    FakeText t(width, 1);
    t.clear();
    l.draw(t, 0, 0, width);
    return t.row(0);
}

static void tagTable() {
    std::printf("xTagTable\n");
    static bool run = true;
    static int8_t i8 = -5;
    static uint8_t u8 = 200;
    static int16_t i16 = -300;
    static uint16_t u16 = 60000;
    static int32_t i32 = -70000;
    static uint32_t u32 = 4000000000u;
    static float f = 1.5f;
    static double d = 2.25;
    static FakeBme bme;
    static const xTagTable::Entry entries[] = {
        xTagTable::var("run", run, true),
        xTagTable::var("i8", i8, true),
        xTagTable::var("u8", u8, true),
        xTagTable::var("i16", i16, true),
        xTagTable::var("u16", u16, true),
        xTagTable::var("i32", i32, true),
        xTagTable::var("u32", u32, true),
        xTagTable::var("f", f, true),
        xTagTable::var("d", d, true),
        xTagTable::var("ro", f),
        xTagTable::get("bme.temp", [](const void* s) { return (double)static_cast<const Thermometer*>(s)->getTemperature(); },
                       static_cast<const Thermometer*>(&bme)),
    };
    xTagTable tags(entries, 11);
    xTagValue v;
    check(tags.find("u32") == 6 && tags.find("nope") == -1 && tags.find(nullptr) == -1, "find by name");
    check(tags.read(0, v) && v.kind == xTagValue::Kind::Bool && v.b, "a bool reads as a bool");
    bool all = true;
    const double want[] = {0, -5, 200, -300, 60000, -70000, 4000000000.0, 1.5, 2.25, 1.5};
    for (int i = 1; i <= 9; ++i) all = all && tags.read(i, v) && v.kind == xTagValue::Kind::Number && v.number == want[i];
    check(all, "every integer and real type as a number");
    check(tags.read(10, v) && std::fabs(v.number - 21.46) < 1e-5, "a getter: a sensor through its interface");
    check(!tags.read(11, v) && !tags.read(-1, v), "no such handle");

    check(tags.write(1, xTagValue::num(-128)) && i8 == -128 && !tags.write(1, xTagValue::num(-129)) && i8 == -128, "int8 range");
    check(tags.write(2, xTagValue::num(255)) && u8 == 255 && !tags.write(2, xTagValue::num(256)) && !tags.write(2, xTagValue::num(-1)),
          "uint8 range");
    check(!tags.write(2, xTagValue::num(2.5)) && u8 == 255, "2.5 into an integer: refused");
    check(tags.write(3, xTagValue::num(32767)) && !tags.write(3, xTagValue::num(32768)) && i16 == 32767, "int16 range");
    check(tags.write(4, xTagValue::num(65535)) && !tags.write(4, xTagValue::num(65536)), "uint16 range");
    check(tags.write(5, xTagValue::num(-2147483648.0)) && i32 == INT32_MIN && !tags.write(5, xTagValue::num(2147483648.0)),
          "int32 range");
    check(tags.write(6, xTagValue::num(4294967295.0)) && u32 == 4294967295u && !tags.write(6, xTagValue::num(4294967296.0)),
          "uint32 range");
    check(tags.write(7, xTagValue::num(0.1)) && f == 0.1f && !tags.write(7, xTagValue::num(1e39)), "float: rounded; too big refused");
    check(tags.write(8, xTagValue::num(1e300)) && d == 1e300, "double");
    check(!tags.write(8, xTagValue::num(NAN)) && !tags.write(8, xTagValue::num(INFINITY)) && d == 1e300, "NaN, inf refused");
    check(tags.write(0, xTagValue::boolean(false)) && !run && tags.write(0, xTagValue::num(1)) && run, "bool from a bool or 0/1");
    check(!tags.write(0, xTagValue::num(2)) && run, "2 into a bool: refused");
    check(tags.write(1, xTagValue::boolean(true)) && i8 == 1, "a bool into an integer: 1");
    check(!tags.write(9, xTagValue::num(3)) && f == 0.1f, "read-only variable refused");
    check(!tags.write(10, xTagValue::num(3)), "a getter refused");
    check(!tags.write(7, xTagValue::none()) && !tags.write(42, xTagValue::num(1)), "no value, no such tag");

    struct L { int lock = 0, unlock = 0; } l;
    tags.setLock([](void* c) { ++static_cast<L*>(c)->lock; }, [](void* c) { ++static_cast<L*>(c)->unlock; }, &l);
    tags.read(7, v);
    tags.write(7, xTagValue::num(3));
    tags.write(2, xTagValue::num(2.5));       // refused inside the lock: still unlocked
    tags.write(0, xTagValue::num(2));         // refused before it
    check(l.lock == 3 && l.unlock == 3, "the lock around each access, released when refused");
}

static void labels() {
    std::printf("xLabel\n");
    float temp = 21.46f;
    int32_t count = 42;
    bool pump = true;
    FakeBme bme;
    static float level = 72.46f;
    static bool alarm = false;
    static const xTagTable::Entry entries[] = {
        xTagTable::var("level", level),
        xTagTable::var("alarm", alarm),
    };
    xTagTable tags(entries, 2);

    xLabel t = xLabel::of("Temp", temp, 1, "\x7F" "C");
    check(drawLabel(t, 16) == "Temp      21.5\x7F" "C", "caption left, value and unit right");
    temp = NAN;
    check(drawLabel(t, 16) == "Temp        --\x7F" "C", "NaN: --");
    temp = -0.04f;
    check(drawLabel(t, 16) == "Temp       0.0\x7F" "C", "no -0.0");
    temp = 123456.7f;
    check(drawLabel(t, 10) == "123456.7\x7F" "C", "exactly fits: the caption gives way");
    check(drawLabel(t, 11) == " 123456.7\x7F" "C", "one more cell: not enough for a caption and its space");
    check(drawLabel(t, 9) == "#######\x7F" "C", "too long: # in the value's cells, the unit kept");
    xLabel c = xLabel::of("Count", count);
    check(drawLabel(c, 10) == "Count   42", "an int, no unit");
    xLabel p = xLabel::of("Pump", pump, "run", "stop");
    check(drawLabel(p, 10) == "Pump   run", "a bool as on text");
    pump = false;
    check(drawLabel(p, 10) == "Pump  stop", "and off text");
    xLabel g = xLabel::fn("Press", [](const void* s) { return (double)static_cast<const Barometer*>(s)->getPressure() / 100; },
                          static_cast<const Barometer*>(&bme), 1, "hPa");
    check(drawLabel(g, 16) == "Press  1013.3hPa", "a function: a sensor's interface");
    xLabel lvl = xLabel::tag("Level", tags, "level", 0, "%");
    check(drawLabel(lvl, 10) == "Level  72%", "a tag") ;
    xLabel al = xLabel::tagState("High", tags, "alarm", "ALARM", "ok");
    check(drawLabel(al, 10) == "High    ok", "a bool tag as on/off text");
    xLabel miss = xLabel::tag("Gone", tags, "nope", 1, "V");
    check(drawLabel(miss, 10) == "Gone   --V", "a missing tag: --");
    xLabel head = xLabel::text("Outside");
    check(drawLabel(head, 10) == "Outside   " && head.value().kind == xTagValue::Kind::None, "a caption only");
    xLabel longCap = xLabel::of("Temperature", temp = 5, 0, "C");
    check(drawLabel(longCap, 8) == "Tempe 5C", "a long caption cut, a space kept before the value");
    char buf[4];
    temp = 21.46f;
    check(t.valueText(buf, sizeof buf) == kFormatTooLong, "valueText: too long for the buffer");
}

static void cells() {
    std::printf("xCell and xCellScreen\n");
    float v[6] = {1, 2, 3, 4, 5, 6};
    xLabel ls[6] = {
        xLabel::of("a", v[0], 0), xLabel::of("b", v[1], 0), xLabel::of("c", v[2], 0),
        xLabel::of("d", v[3], 0), xLabel::of("e", v[4], 0), xLabel::of("f", v[5], 0),
    };
    xCell left(0, 0, 10, 4, ls, 6, "Six");
    float w[2] = {7, 8};
    xLabel rs[2] = {xLabel::of("x", w[0], 1), xLabel::of("y", w[1], 1)};
    xCell right(11, 1, 9, 3, rs, 2);
    check(left.labelRows() == 3 && left.scrolls() && !right.scrolls(), "rows for labels; who scrolls");
    FakeText t(20, 4);
    t.clear();
    left.render(t);
    right.render(t);
    check(t.row(0) == "Six                 " && t.invRow(0) == "11111111110000000000", "title row, inverse, the cell's width");
    check(t.row(1) == "a        1 x     7.0" && t.row(3) == "c        3          ", "labels a row each, two cells side by side");
    xCell* const cellList[] = {&left, &right};
    xCellScreen screen(cellList, 2);
    Nav nav;
    screen.onKey(xKey::Down, xKeyAction::Pressed, nav);
    screen.onKey(xKey::Down, xKeyAction::Repeat, nav);
    t.clear();
    screen.render(t);
    check(left.first() == 2 && t.row(1).substr(0, 10) == "c        3" && right.first() == 0, "Down scrolls the cell that has more");
    for (int i = 0; i < 9; ++i) screen.onKey(xKey::Down, xKeyAction::Pressed, nav);
    check(left.first() == 3, "no further than the last label");
    for (int i = 0; i < 9; ++i) screen.onKey(xKey::Up, xKeyAction::Pressed, nav);
    check(left.first() == 0, "Up back to the first");
    screen.onKey(xKey::Back, xKeyAction::Pressed, nav);
    check(nav.pops == 1, "Back pops");
    xCell flat(0, 0, 20, 2, ls, 6);
    t.clear();
    flat.render(t);
    check(t.row(0).substr(0, 4) == "a   " && t.row(2) == std::string(20, ' '), "no title: labels from the top row, height kept");
}

// xTagTable behind xHmi: a layout's tags from the application's variables.
static void behindHmi() {
    std::printf("xTagTable behind xHmi\n");
    static float level = 55.5f;
    static const char* const names[] = {"level"};
    static const xHmiItem items[] = {
        {xHmiKind::Text, 0, 0, 0, 0, xHmiAlign::Right, false, kHmiNoTag, "Level", nullptr, nullptr, nullptr, nullptr, 0, nullptr},
        {xHmiKind::Value, 8, 0, 5, 1, xHmiAlign::Right, false, 0, nullptr, "%", nullptr, nullptr, nullptr, 0, nullptr},
    };
    static const xHmiScreen screens[] = {{"home", items, 2, {kHmiNoScreen, kHmiNoScreen, kHmiNoScreen, kHmiNoScreen, kHmiNoScreen, kHmiNoScreen}}};
    static const xHmiLayout layout = {20, 2, 500, names, 1, screens, 1, 30000, 60000};
    static const xTagTable::Entry entries[] = {xTagTable::var("level", level)};
    xTagTable tags(entries, 1);
    xHmi hmi(layout, tags);
    Nav nav;
    hmi.onEnter(nav);
    FakeText t(20, 2);
    t.clear();
    hmi.render(t);
    check(t.row(0) == "Level    55.5%      ", "an HMI value from a variable");
}

// The panel's rules for a value typed elsewhere (the shell).
static void fieldRules() {
    std::printf("xHmi::fieldAccepts\n");
    static const xHmiEdit halves = {"Halves", 0, 10, 0.5, xHmiLevel::None};
    static const xHmiEdit odd = {"Odd", 1, 9, 2, xHmiLevel::None};
    static const xHmiEdit lvl = {"State", 0, 0, 0, xHmiLevel::Operator};
    static const xHmiChoice opts[] = {{"A", 0}, {"B", 5}};
    xHmiItem v = {xHmiKind::Value, 0, 0, 5, 1, xHmiAlign::Right, false, 0, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &halves};
    xTagValue out;
    check(xHmi::fieldAccepts(v, 2.5, out) && out.kind == xTagValue::Kind::Number && out.number == 2.5, "a whole step");
    check(!xHmi::fieldAccepts(v, 2.3, out), "within the decimals but not a step: refused");
    check(xHmi::fieldAccepts(v, 0, out) && xHmi::fieldAccepts(v, 10, out) && !xHmi::fieldAccepts(v, 10.5, out) &&
          !xHmi::fieldAccepts(v, -0.5, out), "min and max themselves, nothing past them");
    v.decimals = 0;
    check(!xHmi::fieldAccepts(v, 2.5, out) && xHmi::fieldAccepts(v, 3, out), "a step the field can't show: refused");
    v.decimals = 0;
    v.edit = &odd;
    check(xHmi::fieldAccepts(v, 3, out) && !xHmi::fieldAccepts(v, 4, out), "steps counted from min");
    check(!xHmi::fieldAccepts(v, NAN, out) && !xHmi::fieldAccepts(v, INFINITY, out), "NaN, inf");
    xHmiItem st = {xHmiKind::State, 0, 0, 3, 0, xHmiAlign::Left, false, 0, nullptr, nullptr, "ON", "OFF", nullptr, 0, &lvl};
    check(xHmi::fieldAccepts(st, 1, out) && out.kind == xTagValue::Kind::Bool && out.b &&
          xHmi::fieldAccepts(st, 0, out) && !out.b && !xHmi::fieldAccepts(st, 0.5, out), "a state: 0 or 1, as a bool");
    xHmiItem ch = {xHmiKind::Choice, 0, 0, 1, 0, xHmiAlign::Left, false, 0, nullptr, nullptr, nullptr, nullptr, opts, 2, &lvl};
    check(xHmi::fieldAccepts(ch, 5, out) && out.number == 5 && !xHmi::fieldAccepts(ch, 1, out), "a choice: one of its values");
    st.edit = nullptr;
    check(!xHmi::fieldAccepts(st, 1, out), "not editable: never");
}

int main() {
    fieldRules();
    tagTable();
    labels();
    cells();
    behindHmi();
    std::printf("\n%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
