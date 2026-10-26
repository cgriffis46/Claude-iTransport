/*
 * terminal_test.cpp
 *
 * Host test for the serial terminal display: xTerminal (what it sends,
 * replayed on a VT100 model; minimal updates; two buffers in turn; a
 * stuck UART; redraw; the log pane), xTerminalKeys, xDisplayMirror,
 * xLogLines and xLogScreen, and the terminal and the mirror under xGui
 * (stub CMSIS-RTOS2). ID is the iDisplay folder, IT itransport:
 *
 *   g++ -std=c++17 -Wall -Wextra -I$ID/hw/freertos/test/stub -I$ID/hw/freertos/inc -I$ID/inc \
 *       -I$ID/gui/inc -I$ID/hmi/inc -I$ID/terminal/inc -I$IT/inc terminal_test.cpp \
 *       $ID/terminal/src/x*.cpp $ID/hw/freertos/src/xGui.cpp $ID/gui/src/x*.cpp $ID/hmi/src/x*.cpp \
 *       $ID/src/[iMFx]*.cpp -o terminal_test
 */

#include <algorithm>
#include <cstring>
#include "TermSim.h"
#include "xTerminal.h"
#include "xTerminalKeys.h"
#include "xDisplayMirror.h"
#include "xLogLines.h"
#include "xLogScreen.h"
#include "xGui.h"

using namespace idisplay;

uint32_t g_tick = 0;
uint32_t g_slept = 0;
std::vector<uint32_t> g_delays;
int g_threadsCreated = 0;
uint32_t g_lastStackSize = 0;
bool g_failQueueNew = false;
bool g_failTimerNew = false;

// Runs a flush to the end, the UART finishing each send after each main().
static int flush(xTerminalBase& t, SlowUart& u, uint32_t now = 0) {
    t.requestFlush();
    int steps = 0;
    do {
        t.main(now);
        u.finish();
    } while (!t.idle() && !t.failed() && ++steps < 1000);
    return steps;
}

static bool rowsAre(const Vt100& vt, const std::vector<std::string>& want) {
    bool ok = true;
    for (size_t r = 0; r < want.size(); ++r) {
        if (vt.row((int)r) != want[r]) {
            std::printf("        row %zu: \"%s\"\n             want \"%s\"\n", r, vt.row((int)r).c_str(), want[r].c_str());
            ok = false;
        }
    }
    return ok;
}

static void basics() {
    std::printf("xTerminal: drawing, minimal updates\n");
    Vt100 vt(22, 6);
    SlowUart u(&vt);
    xTerminal<20, 4> t(u, xTerminalConfig());
    check(t.width() == 22 && t.height() == 6 && t.cols() == 20 && t.rows() == 4, "20x4 framed: 22x6 on the terminal");
    t.clear();
    t.printAt(0, 0, "Hello");
    t.printAt(15, 3, "world");
    flush(t, u);
    check(rowsAre(vt, {"+--------------------+",
                       "|Hello               |",
                       "|                    |",
                       "|                    |",
                       "|               world|",
                       "+--------------------+"}), "the first flush: framed, every cell");
    check(vt.clears == 1 && vt.cursorHidden && vt.errors == 0 && vt.offScreen == 0,
          "cleared once, cursor hidden, no stray sequences");
    check(u.wire.compare(0, 4, "\x1b[0m") == 0, "starts with attributes off");

    const size_t before = u.bytes;
    const int writes = u.writes;
    t.clear();
    t.printAt(0, 0, "Hello");
    t.printAt(15, 3, "world");
    flush(t, u);
    check(u.bytes == before && u.writes == writes, "nothing changed: nothing sent");

    t.clear();
    t.printAt(0, 0, "Jello");
    t.printAt(15, 3, "world");
    u.wire.clear();
    flush(t, u);
    check(u.wire == "\x1b[2;2HJ", "one cell changed: ESC[2;2HJ");

    t.clear();
    t.printAt(0, 0, "Jelly");
    t.printAt(15, 3, "wOrlD");
    u.wire.clear();
    flush(t, u);
    check(u.wire == "\x1b[2;6Hy\x1b[5;18HO\x1b[5;21HD", "three cells: each moved to (none after the right edge)");

    t.clear();
    t.printAt(0, 0, "Jelly");
    t.setCursor(2, 1);
    t.setInverse(true);
    t.print("AB");
    t.setInverse(false);
    t.print("C");
    t.printAt(15, 3, "wOrlD");
    u.wire.clear();
    flush(t, u);
    check(vt.row(2) == "|  ABC               |" && vt.invRow(2) == "0001100000000000000000", "inverse shown");
    check(u.wire == "\x1b[3;4H\x1b[7mAB\x1b[27mC", "a run: one move, inverse on and off");

    t.clear();
    t.printAt(0, 0, "21.5\x7F" "C");
    t.putChar('\x01');
    t.putChar((char)0xDF);
    u.wire.clear();
    flush(t, u);
    check(vt.row(1) == "|21.5@C??            |", "degree sign as UTF-8, other bytes as ?");
    check(u.wire.find("\xC2\xB0") != std::string::npos && vt.errors == 0, "C2 B0 on the wire");
    check(vt.row(4) == "|                    |" && vt.row(2) == "|                    |", "cells no longer drawn are blanked");
}

static void bigUpdate() {
    std::printf("xTerminal: an update bigger than a buffer\n");
    Vt100 vt(42, 12);
    SlowUart u(&vt);
    xTerminal<40, 10> t(u, xTerminalConfig());
    for (int pass = 0; pass < 3; ++pass) {
        t.clear();
        std::vector<std::string> want(12);
        want[0] = want[11] = "+" + std::string(40, '-') + "+";
        for (uint8_t r = 0; r < 10; ++r) {
            std::string row = "|";
            for (uint8_t c = 0; c < 40; ++c) {
                const char ch = (char)('A' + (r * 7 + c * 3 + pass) % 26);
                t.setCursor(c, r);
                t.setInverse((c + r + pass) % 2 == 0);
                t.putChar(ch);
                row += ch;
            }
            want[r + 1] = row + "|";
        }
        t.setInverse(false);
        const int writes = u.writes;
        flush(t, u);
        bool inv = true;
        for (int r = 1; r <= 10; ++r)
            for (int c = 1; c <= 40; ++c) inv = inv && (vt.invRow(r)[c] == '1') == ((c - 1 + r - 1 + pass) % 2 == 0);
        check(rowsAre(vt, want) && inv && vt.errors == 0, pass == 0 ? "400 cells, inverse every other one" : "and changed again");
        check(u.writes - writes > 3, "in several sends, each from the buffer not in flight");
    }
}

static int g_sleeps = 0;
static void countSleep(uint32_t) { ++g_sleeps; }

static void stuck() {
    std::printf("xTerminal: a stuck UART\n");
    Vt100 vt(22, 6);
    SlowUart u(&vt);
    xTerminalConfig cfg;
    cfg.sleep = countSleep;
    cfg.stuckMs = 1000;
    cfg.backoffMs = 2000;
    xTerminal<20, 4> t(u, cfg);
    t.clear();
    t.print("one");
    flush(t, u, 0);
    u.stuck = true;
    t.clear();
    t.print("two");
    t.requestFlush();
    g_sleeps = 0;
    t.main(100);
    t.main(600);
    check(!t.failed() && !t.idle() && g_sleeps == 2, "refused: sleeps, not failed yet");
    t.main(1099);
    check(!t.failed(), "999 ms: not yet");
    t.main(1100);
    check(t.failed() && t.failures() == 1, "1000 ms of refusals: failed");
    u.stuck = false;
    t.main(2000);
    t.main(3099);
    check(t.failed() && vt.row(1) == "|one                 |", "backing off: nothing sent");
    t.clear();
    t.print("three");
    t.main(3100);
    int steps = 0;
    while (!t.idle() && ++steps < 100) { u.finish(); t.main(3100); }
    u.finish();
    check(!t.failed() && vt.clears == 2 && vt.row(1) == "|three               |" && vt.row(0)[0] == '+',
          "after the backoff: cleared, everything sent again");
}

static void redraw() {
    std::printf("xTerminal: redraw, no frame, the log pane\n");
    Vt100 vt(22, 6);
    SlowUart u(&vt);
    xTerminal<20, 4> t(u, xTerminalConfig());
    t.clear();
    t.print("kept");
    flush(t, u);
    Vt100 fresh(22, 6);                 // the terminal closed and opened again
    u.vt = &fresh;
    flush(t, u);
    check(fresh.row(1) == "......................", "nothing changed: the new terminal shows nothing");
    t.redraw();
    flush(t, u);
    check(fresh.clears == 1 && fresh.row(1) == "|kept                |" && fresh.row(5)[0] == '+', "redraw(): all of it again");

    xLogLines<4, 30> log;
    xTerminalConfig cfg;
    cfg.frame = false;
    cfg.log = &log;
    Vt100 v2(24, 6);
    SlowUart u2(&v2);
    xTerminal<16, 2, 3, 24> t2(u2, cfg);
    check(t2.width() == 24 && t2.height() == 6, "16x2 with a 3 row pane 24 wide: 24x6");
    xLogLinesBase::tap("1 0 a\r\n2 0 b", 12, &log);
    t2.clear();
    t2.print("value");
    flush(t2, u2);
    check(rowsAre(v2, {"value                   ",
                       "                        ",
                       "------------------------",
                       "                        ",
                       "                        ",
                       "1 0 a                   "}), "the pane: the one complete line at the bottom");
    check(v2.row(2) == "------------------------" && v2.row(5) == "1 0 a                   " && v2.row(4) == "                        ",
          "a line of - between them; the line in progress not shown");
    xLogLinesBase::tap("\r\n3 0 a line longer than twenty-four\r\n", 39, &log);
    flush(t2, u2);
    check(v2.row(3) == "1 0 a                   " && v2.row(4) == "2 0 b                   " &&
          v2.row(5) == "3 0 a line longer than t", "new lines push up; a long one cut at the pane's width");
    check(v2.errors == 0 && v2.offScreen == 0, "nothing off the screen");
}

static void keys() {
    std::printf("xTerminalKeys\n");
    struct Got { std::string s; int redraws = 0; } got;
    xTerminalKeys k([](xKey key, xKeyAction a, void* c) {
                        static const char names[] = "UDEBLR";
                        auto* g = static_cast<Got*>(c);
                        g->s += a == xKeyAction::Pressed ? names[(int)key] : '?';
                    }, &got,
                    [](void* c) { ++static_cast<Got*>(c)->redraws; }, &got);
    auto feed = [&](const char* s, size_t n) { for (size_t i = 0; i < n; ++i) k.onByteReceived((uint8_t)s[i]); };
    feed("\x1b[A\x1b[B\x1b[C\x1b[D", 12);
    check(got.s == "UDRL", "ESC [ A..D: Up Down Right Left");
    got.s.clear();
    feed("\x1bOA\x1bOB\x1b[1;5C\x1b[1;2D", 18);
    check(got.s == "UDRL", "ESC O A..D and modifiers");
    got.s.clear();
    feed("\r\n\n\r\r", 5);
    check(got.s == "EEEE", "CR LF one Enter, LF and CR each one");
    got.s.clear();
    feed("\x7f\b\x1b\x1b", 4);
    check(got.s == "BBB", "DEL, Backspace, Esc Esc: Back");
    got.s.clear();
    feed("x\x1bx\x1b[3~\x1bOP\x1b\r", 13);
    check(got.s == "E", "other keys ignored; Esc then Enter: Enter");
    feed("\x0c", 1);
    check(got.redraws == 1, "Ctrl-L: redraw");
    xTerminalKeys none(nullptr, nullptr);
    for (int b = 0; b < 256; ++b) none.onByteReceived((uint8_t)b);
    check(true, "no callbacks: every byte ignored safely");
}

// A character display in RAM, as the panel.
class FakeText : public iTextSurface {
public:
    FakeText(uint8_t c, uint8_t r) : iTextSurface(c, r), cells(c * r, ' '), inv(c * r, '0') {}
    void clear() override { std::fill(cells.begin(), cells.end(), ' '); std::fill(inv.begin(), inv.end(), '0'); homeCursor(); }
    std::string row(uint8_t r) const { return std::string(cells.begin() + r * cols(), cells.begin() + (r + 1) * cols()); }
    std::string invRow(uint8_t r) const { return std::string(inv.begin() + r * cols(), inv.begin() + (r + 1) * cols()); }
    void showEditCursor(uint8_t c, uint8_t r) override { editCol = c; editRow = r; }
    int editCol = -1, editRow = -1;
protected:
    void drawCell(uint8_t c, uint8_t r, char ch, bool i) override { cells[r * cols() + c] = ch; inv[r * cols() + c] = i ? '1' : '0'; }
private:
    std::vector<char> cells, inv;
};

class FakeDisplay : public iDisplayDevice {
public:
    FakeDisplay(uint8_t c, uint8_t r) : surface(c, r) {}
    iTextSurface& text() override { return surface; }
    void requestFlush() override { ++flushes; pending = steps; }
    void main(uint32_t) override { ++mains; if (pending) --pending; }
    bool idle() const override { return pending == 0; }
    bool failed() const override { return isFailed; }
    FakeText surface;
    int flushes = 0, mains = 0, steps = 0, pending = 0;
    bool isFailed = false;
};

class TextScreen : public xScreen {
public:
    void onKey(xKey k, xKeyAction, xNavigator&) override { last = k; ++presses; }
    void render(iTextSurface& s) override {
        s.printAt(0, 0, "Level");
        s.setCursor(8, 0);
        s.setInverse(true);
        s.print(value);
        s.setInverse(false);
        s.print(" %");
        s.showEditCursor(8, 0);
    }
    int32_t value = 72;
    xKey last = xKey::Up;
    int presses = 0;
};

static SlowUart* g_guiUart = nullptr;
static void finishWhileSleeping(uint32_t) { if (g_guiUart) g_guiUart->finish(); }

static void mirror() {
    std::printf("xDisplayMirror, and both under xGui\n");
    FakeDisplay lcd(20, 4);
    Vt100 vt(22, 6);
    SlowUart u(&vt);
    xTerminalConfig cfg;
    cfg.sleep = finishWhileSleeping;
    g_guiUart = &u;
    xTerminal<20, 4> term(u, cfg);
    xDisplayMirror both(lcd, term);
    check(both.cols() == 20 && both.rows() == 4 && both.graphics() == nullptr, "20x4 like both, no graphics");

    TextScreen screen;
    xGui gui(both, screen);
    check(gui.start(), "xGui started over the mirror");
    gui.begin();
    u.finish();
    check(lcd.surface.row(0) == "Level   72 %        " && lcd.surface.invRow(0) == "00000000110000000000", "the panel");
    check(vt.row(1) == "|Level   72 %        |" && vt.invRow(1).substr(1, 20) == "00000000110000000000", "the terminal, the same");
    check(lcd.surface.editCol == 8 && lcd.flushes == 1, "edit cursor and flush passed on");

    xTerminalKeys keys([](xKey k, xKeyAction a, void* g) { static_cast<xGui*>(g)->post(xGuiEvent::keyEvent(k, a)); }, &gui,
                       [](void* t) { static_cast<xTerminalBase*>(t)->redraw(); }, &term);
    u.setRxSink(keys);
    u.type("\x1b[B");
    check(gui.runOnce(0) && screen.last == xKey::Down && screen.presses == 1, "a key typed on the terminal reaches the screen");
    screen.value = 73;
    gui.post(xGuiEvent::refresh());
    gui.runOnce(0);
    u.finish();
    check(vt.row(1) == "|Level   73 %        |" && lcd.surface.row(0) == "Level   73 %        ", "a refresh redraws both");

    lcd.steps = 3;
    lcd.isFailed = false;
    both.requestFlush();
    check(!both.idle(), "one still sending: not idle");
    both.main(0); both.main(0); both.main(0); u.finish();
    check(both.idle() && !both.failed(), "both done: idle");
    lcd.steps = 1000;
    lcd.isFailed = true;
    both.requestFlush();
    both.main(0);
    u.finish();
    check(both.idle() && !both.failed(), "one failed: the other isn't held up, and the mirror hasn't failed");
    u.stuck = true;
    term.clear(); term.print("x");
    term.requestFlush();
    for (uint32_t ms = 0; ms <= 1000; ms += 100) term.main(ms);
    check(term.failed() && both.failed(), "both failed: failed");
    g_guiUart = nullptr;

    FakeDisplay small(16, 2);
    xDisplayMirror m2(small, term);
    check(m2.cols() == 16 && m2.rows() == 2, "different sizes: the smaller in each direction");
}

static void logLines() {
    std::printf("xLogLines\n");
    xLogLines<3, 8> log;
    struct Locks { int lock = 0, unlock = 0, depth = 0, maxDepth = 0; } locks;
    log.setLock([](void* c) { auto* l = static_cast<Locks*>(c); ++l->lock; l->maxDepth = std::max(l->maxDepth, ++l->depth); },
                [](void* c) { auto* l = static_cast<Locks*>(c); ++l->unlock; --l->depth; }, &locks);
    char buf[16];
    check(log.count() == 0 && log.copy(0, buf, sizeof buf) == 0 && buf[0] == 0, "empty");
    log.append("abc\r\ndefghijklmn\npart", 21);
    check(log.count() == 2 && log.total() == 2, "two complete lines; the part not yet");
    check(log.copy(0, buf, sizeof buf) == 8 && std::string(buf) == "defghijk", "newest first, cut to the width");
    log.copy(1, buf, sizeof buf);
    check(std::string(buf) == "abc", "CR dropped");
    log.append("ial\n4\n5\n", 8);
    check(log.count() == 3 && log.total() == 5, "the oldest go");
    std::string all;
    for (uint16_t i = 0; i < 3; ++i) { log.copy((uint16_t)(2 - i), buf, sizeof buf); all += std::string(buf) + "|"; }
    check(all == "partial|4|5|", "a line in two pieces joined");
    check(log.copy(3, buf, sizeof buf) == 0 && buf[0] == 0, "past the oldest: nothing");
    char tiny[4];
    check(log.copy(2, tiny, sizeof tiny) == 3 && std::string(tiny) == "par", "a small buffer: cut, ended");
    check(locks.lock == locks.unlock && locks.maxDepth == 1 && locks.lock > 0, "locked around each access, never nested");
    log.append("\n", 1);
    log.copy(0, buf, sizeof buf);
    check(std::string(buf) == "" && log.total() == 6, "an empty line is a line");
}

struct Nav : public xNavigator {
    void show(xScreen&) override {}
    void push(xScreen&) override {}
    void pop() override { ++pops; }
    void home() override {}
    int pops = 0;
};

static void logScreen() {
    std::printf("xLogScreen\n");
    xLogLines<16, 32> log;
    char line[40];
    for (int i = 1; i <= 10; ++i) {
        std::snprintf(line, sizeof line, "%d 0 tag what %d abcdefghijklmnop\n", i, i);
        log.append(line, std::strlen(line));
    }
    xLogScreen s(log);
    Nav nav;
    FakeText t(20, 4);
    auto draw = [&]() { t.clear(); s.render(t); };
    s.onEnter(nav);
    draw();
    check(t.row(0) == "7 0 tag what 7 abcde" && t.row(3) == "10 0 tag what 10 abc", "the newest four, newest at the bottom");
    s.onKey(xKey::Up, xKeyAction::Pressed, nav);
    draw();
    check(t.row(3) == "9 0 tag what 9 abcde" && s.back() == 1, "Up: one older");
    for (int i = 0; i < 20; ++i) s.onKey(xKey::Up, xKeyAction::Repeat, nav);
    draw();
    check(t.row(0) == "1 0 tag what 1 abcde" && s.back() == 6, "no further than the oldest");
    log.append("11 0 new\n", 9);
    draw();
    check(t.row(0) == "1 0 tag what 1 abcde" && s.back() == 7, "scrolled back: stays put as lines come");
    for (int i = 0; i < 20; ++i) s.onKey(xKey::Down, xKeyAction::Pressed, nav);
    draw();
    check(t.row(3) == "11 0 new            " && s.back() == 0, "Down to the newest");
    log.append("12 0 newer\n", 11);
    draw();
    check(t.row(3) == "12 0 newer          ", "at the newest: follows new lines");
    s.onKey(xKey::Right, xKeyAction::Pressed, nav);
    draw();
    check(s.shift() == 10 && t.row(2) == "                    " && t.row(0) == "at 9 abcdefghijklmno", "Right: half a width over");
    s.onKey(xKey::Right, xKeyAction::Pressed, nav);
    s.onKey(xKey::Right, xKeyAction::Pressed, nav);
    check(s.shift() == 20, "no further than the width allows");
    s.onKey(xKey::Left, xKeyAction::Pressed, nav);
    s.onKey(xKey::Left, xKeyAction::Pressed, nav);
    s.onKey(xKey::Left, xKeyAction::Pressed, nav);
    check(s.shift() == 0, "Left back to the start");
    s.onKey(xKey::Back, xKeyAction::Pressed, nav);
    s.onKey(xKey::Back, xKeyAction::Repeat, nav);
    check(nav.pops == 1, "Back pops (once, not on repeat)");
}

int main() {
    basics();
    bigUpdate();
    stuck();
    redraw();
    keys();
    mirror();
    logLines();
    logScreen();
    std::printf("\n%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
