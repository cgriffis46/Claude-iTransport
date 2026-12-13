/*
 * shell_test.cpp
 *
 * Host test for xShell over the example HMI (hmi/examples/plant.json):
 * the commands, set's rules (the panel's), PINs and lockout, the unlock
 * timeout, the audit, line editing, long listings through a small output
 * ring, and full rings. GEN is hmi_gen.py's output (python3 hmi_gen.py
 * plant.json --samples --out-dir GEN), ID the iDisplay folder, IT
 * itransport, IA iAuth, IR iRadio:
 *
 *   g++ -std=c++17 -Wall -Wextra -IGEN -I$ID/inc -I$ID/gui/inc -I$ID/hmi/inc -I$ID/terminal/inc \
 *       -I$IT/inc -I$IA/inc -I$IR/crypto/inc shell_test.cpp GEN/plant_hmi.cpp $ID/terminal/src/x*.cpp \
 *       $ID/hmi/src/x*.cpp $ID/gui/src/x*.cpp $ID/src/[iMFx]*.cpp $IA/src/*.cpp -o shell_test
 */

#include <cmath>
#include <cstring>
#include "TermSim.h"
#include "xShell.h"
#include "plant_hmi.h"
#include "plant_hmi_samples.h"

using namespace idisplay;

class FakeTags : public iTagSource {
public:
    struct Tag { std::string name; bool isBool; double value; bool readOnly; };
    std::vector<Tag> tags;
    void set(const char* name, double v, bool isBool = false) {
        for (Tag& t : tags) if (t.name == name) { t.isBool = isBool; t.value = v; return; }
        tags.push_back(Tag{name, isBool, v, false});
    }
    Tag* get(const char* name) { for (Tag& t : tags) if (t.name == name) return &t; return nullptr; }
    void loadSamples() { for (const plant_hmi_sample* s = plant_hmi_samples; s->tag; ++s) set(s->tag, s->value, s->isBool); }
    int32_t find(const char* name) override {
        for (size_t i = 0; i < tags.size(); ++i) if (tags[i].name == name) return (int32_t)i;
        return -1;
    }
    bool read(int32_t h, xTagValue& out) override {
        if (h < 0 || (size_t)h >= tags.size()) return false;
        out = tags[h].isBool ? xTagValue::boolean(tags[h].value != 0) : xTagValue::num(tags[h].value);
        return true;
    }
    bool write(int32_t h, const xTagValue& v) override {
        if (h < 0 || (size_t)h >= tags.size() || tags[h].readOnly || v.kind == xTagValue::Kind::None) return false;
        tags[h].isBool = v.kind == xTagValue::Kind::Bool;
        tags[h].value = v.kind == xTagValue::Kind::Bool ? (v.b ? 1 : 0) : v.number;
        return true;
    }
};

struct Audit {
    int calls = 0;
    std::string tag;
    xTagValue before, after;
    bool written = false;
    xHmiLevel level = xHmiLevel::None;
};

static void audit(const char* tag, const xTagValue& before, const xTagValue& after, bool written, xHmiLevel l, void* ctx) {
    Audit* a = static_cast<Audit*>(ctx);
    ++a->calls; a->tag = tag; a->before = before; a->after = after; a->written = written; a->level = l;
}

struct Rig {
    FakeTags tags;
    xHmi hmi{plant_hmi, tags};
    SlowUart uart{nullptr};
    xLogLines<8, 40> log;
    xShell shell{uart, hmi, &log, "plant"};
    Audit au;
    uint32_t now = 0;
    Rig() {
        tags.loadSamples();
        hmi.setPin(xHmiLevel::Operator, "1111");
        hmi.setPin(xHmiLevel::Engineer, "2222");
        hmi.setAudit(audit, &au);
        uart.autoFinish = true;
        shell.begin();
        run();
    }
    void run() { for (int i = 0; i < 50; ++i) { shell.poll(now); uart.finish(); } }
    // Types a line and returns what came back.
    std::string cmd(const char* line) {
        uart.wire.clear();
        uart.type(line);
        uart.type("\r");
        run();
        return uart.wire;
    }
};

static bool has(const std::string& s, const char* part) {
    const bool ok = s.find(part) != std::string::npos;
    if (!ok) std::printf("        \"%s\" not in:\n%s\n", part, s.c_str());
    return ok;
}

static void commands() {
    std::printf("commands\n");
    Rig r;
    check(r.uart.sink == &r.shell, "begin() attaches to the UART");
    r.uart.wire.clear();
    r.shell.begin();
    r.run();
    check(r.uart.wire == "\r\nplant shell: help for the commands\r\n> ", "greeting and prompt");
    std::string out = r.cmd("help");
    check(out.compare(0, 6, "help\r\n") == 0 && has(out, "set <tag> <value>") && out.size() > 6 &&
          out.compare(out.size() - 2, 2, "> ") == 0, "help: echoed, the list, a prompt");
    out = r.cmd("tags");
    check(has(out, "tank.level = 72.5 %\r\n") && has(out, "tank.temp = 18.3\xC2\xB0" "C\r\n") &&
          has(out, "line.pressure = -0.04 bar\r\n"), "values as the HMI shows them, degree in UTF-8");
    check(has(out, "pump1.run = RUN\r\n") && has(out, "pump2.run = STOP\r\n") && has(out, "sys.time = 67530\r\n"),
          "states as their text; a time tag as its number");
    check(has(out, "tank.setpoint = 75.0 %  [0.0..100.0 step 0.1, operator]") &&
          has(out, "pump1.mode = AUTO  [AUTO|HAND|OFF, operator]") && has(out, "pump1.enable = ON  [ON|OFF]") &&
          has(out, "alarm.limit = 90 %  [50..100 step 1, engineer]"), "editable fields: what they may be set to");
    // The same with the UART stuck: the listing waits for room, a line at
    // a time, rather than overflowing the ring.
    r.uart.stuck = true;
    r.uart.type("tags\r");
    r.shell.poll(r.now);
    r.shell.poll(r.now);
    check(r.shell.dropped() == 0, "a listing with the UART stuck: it waits, nothing dropped");
    r.uart.stuck = false;
    r.uart.wire.clear();
    r.run();
    check(r.uart.wire == out && r.shell.dropped() == 0, "then all of it, the same");
    int lines = 0;
    for (size_t i = 0; (i = out.find("\r\n", i)) != std::string::npos; i += 2) ++lines;
    check(lines == 1 + plant_hmi.tagCount, "a line a tag");
    check(r.cmd("get tank.level") == "get tank.level\r\ntank.level = 72.5 %\r\n> ", "get");
    check(has(r.cmd("get nope"), "no tag nope\r\n"), "get: no such tag");
    r.tags.set("extra", 0.125);
    check(has(r.cmd("get extra"), "extra = 0.125\r\n"), "get: a tag the HMI doesn't show");
    check(has(r.cmd("frob"), "unknown command (help)"), "unknown command");
    check(has(r.cmd("get a b"), "unknown command") && has(r.cmd("set a b c d e"), "too many words"), "wrong number of words (six)");
    check(r.cmd("") == "\r\n> " && r.cmd("   ") == "   \r\n> ", "an empty line: a prompt");
}

static void setting() {
    std::printf("set\n");
    Rig r;
    check(has(r.cmd("set pump1.enable off"), "written: pump1.enable = OFF") && r.tags.get("pump1.enable")->value == 0 &&
          r.tags.get("pump1.enable")->isBool, "a field with no level: written as a bool");
    check(r.au.calls == 1 && r.au.tag == "pump1.enable" && r.au.before.b && !r.au.after.b && r.au.written &&
          r.au.level == xHmiLevel::None, "audited");
    check(has(r.cmd("set pump1.enable ON"), "pump1.enable = ON") && has(r.cmd("set pump1.enable 0"), "= OFF") &&
          has(r.cmd("set pump1.enable true"), "= ON"), "on/off text in any case, 1/0, true/false");
    check(has(r.cmd("set pump1.enable 2"), "not allowed"), "2 for a state: not allowed");
    check(has(r.cmd("set tank.setpoint 80"), "locked: pin first (operator)") && r.tags.get("tank.setpoint")->value == 75,
          "a level's field: locked");
    std::string out = r.cmd("pin 1111");
    check(has(out, "pin ****\r\n") && has(out, "unlocked: operator\r\nop> "), "a PIN echoed as stars; unlocked; the prompt says so");
    check(has(r.cmd("set tank.setpoint 80.05"), "not allowed: tank.setpoint = 75.0 %  [0.0..100.0 step 0.1, operator]"),
          "more decimals than shown: not allowed");
    check(has(r.cmd("set tank.setpoint 100.1"), "not allowed") && has(r.cmd("set tank.setpoint -0.1"), "not allowed"),
          "outside min..max: not allowed");
    check(has(r.cmd("set tank.setpoint 8x"), "not allowed") && has(r.cmd("set tank.setpoint 1e2"), "not allowed") &&
          has(r.cmd("set tank.setpoint ."), "not allowed"), "not a number");
    const int calls = r.au.calls;
    check(has(r.cmd("set tank.setpoint 80.3"), "written: tank.setpoint = 80.3 %") &&
          r.tags.get("tank.setpoint")->value == 80.3, "within the rules: written");
    check(r.au.calls == calls + 1 && r.au.level == xHmiLevel::Operator && r.au.before.number == 75 && r.au.after.number == 80.3,
          "audited with the level unlocked; refused ones never reach the source");
    check(has(r.cmd("set tank.setpoint +100"), "= 100.0 %") && has(r.cmd("set tank.setpoint 0.0"), "= 0.0 %"), "the limits themselves");
    check(has(r.cmd("set pump1.mode hand"), "pump1.mode = HAND") && r.tags.get("pump1.mode")->value == 1, "a choice by label");
    check(has(r.cmd("set pump1.mode 2"), "= OFF") && has(r.cmd("set pump1.mode 3"), "not allowed"), "a choice by value");
    check(has(r.cmd("set alarm.limit 95"), "locked: pin first (engineer)"), "operator is not enough for an engineer's field");
    check(has(r.cmd("set tank.level 5"), "tank.level: not an editable field") && has(r.cmd("set nope 5"), "not an editable"),
          "only editable fields");
    r.tags.get("pump1.enable")->readOnly = true;
    check(has(r.cmd("set pump1.enable on"), "refused\r\n") && !r.au.written && r.au.tag == "pump1.enable", "the source refuses: said, audited");
    check(has(r.cmd("lock"), "locked\r\n> ") && r.shell.unlocked() == xHmiLevel::None, "lock");
    check(has(r.cmd("pin 2222"), "unlocked: engineer\r\neng> ") && has(r.cmd("set alarm.limit 95"), "= 95 %") &&
          has(r.cmd("set tank.setpoint 50"), "= 50.0 %"), "engineer: its fields and the operator's");
    check(has(r.cmd("set alarm.limit 95.5"), "not allowed"), "a whole-number field: no decimals");
}

static void pins() {
    std::printf("PINs, lockout, unlock timeout\n");
    Rig r;
    check(has(r.cmd("pin 0000"), "wrong PIN\r\n") && has(r.cmd("pin 123"), "wrong PIN") && r.shell.unlocked() == xHmiLevel::None,
          "wrong, and not four digits");
    check(has(r.cmd("pin 9999"), "wrong PIN: locked out for 60 s") && r.shell.lockedOut(), "three wrong: locked out");
    check(has(r.cmd("pin 1111"), "locked out\r\n") && r.shell.unlocked() == xHmiLevel::None, "the right PIN refused while locked out");
    check(has(r.cmd("set tank.setpoint 1"), "locked out"), "set says locked out");
    r.now += xHmi::kLockoutMs - 1;
    check(has(r.cmd("pin 1111"), "locked out"), "59.999 s: still");
    r.now += 1;
    check(has(r.cmd("pin 1111"), "unlocked: operator"), "60 s: the PIN works again");
    check(has(r.cmd("pin 0000"), "wrong PIN") && has(r.cmd("pin 0000"), "wrong PIN") && has(r.cmd("pin 1111"), "unlocked"),
          "the count starts again after a right PIN");
    r.now += plant_hmi.unlockTimeoutMs - 1;
    check(has(r.cmd("set tank.setpoint 60"), "written"), "used before the unlock timeout: still unlocked");
    r.now += plant_hmi.unlockTimeoutMs - 1;
    r.run();
    check(r.shell.unlocked() == xHmiLevel::Operator, "the timeout counts from the last command");
    r.now += 1;
    r.run();
    check(r.shell.unlocked() == xHmiLevel::None && has(r.cmd("set tank.setpoint 61"), "locked: pin first"), "then locked");

    FakeTags tags;
    xHmi noPins(plant_hmi, tags);
    SlowUart u(nullptr);
    u.autoFinish = true;
    xShell s(u, noPins);
    s.begin();
    u.type("pin 0000\r");
    s.poll(0);
    u.finish();
    check(has(u.wire, "wrong PIN") && has(u.wire, "\r\nshell: help"), "no PINs set: nothing unlocks; no name in the greeting");
}

static void editing() {
    std::printf("line editing\n");
    Rig r;
    std::string out = r.cmd("gex\x7ft tank.temp");
    check(has(out, "gex\b \bt tank.temp\r\n") && has(out, "tank.temp = 18.3"), "Backspace rubs out");
    out = r.cmd("\x08\x08get\x1b[A\x1b[D tank.level");
    check(has(out, "tank.level = 72.5") && out.find("\b") == std::string::npos, "Backspace on nothing, arrows ignored");
    r.uart.wire.clear();
    r.uart.type("set pump1.enable off\x03");
    r.run();
    check(has(r.uart.wire, "^C\r\n> ") && r.tags.get("pump1.enable")->value == 1, "Ctrl-C drops the line");
    r.uart.wire.clear();
    r.uart.type("get tank.level\r\n");
    r.run();
    check(r.uart.wire == "get tank.level\r\ntank.level = 72.5 %\r\n> ", "CR LF: one line");
    r.uart.wire.clear();
    r.uart.type("get tank.level\n");
    r.run();
    check(has(r.uart.wire, "tank.level = 72.5"), "LF alone ends a line too");
    r.uart.wire.clear();
    for (int i = 0; i < 10; ++i) { r.uart.type("xxxxxxxxxx"); r.run(); }    // typed, not pasted
    r.uart.type("\r");
    r.run();
    out = r.uart.wire;
    check(out.find(std::string(65, 'x')) == std::string::npos && has(out, std::string(64, 'x').c_str()) &&
          has(out, "unknown command"), "a long line stops at 64 characters");
    out = r.cmd("pin 12\x7f" "111");
    check(has(out, "pin **\b \b***\r\n") && has(out, "unlocked"), "a PIN rubbed out and retyped");

    r.uart.wire.clear();
    std::string burst(100, 'a');
    check(r.shell.rxDropped() == 0, "nothing dropped so far");
    r.uart.type(burst.c_str());
    check(r.shell.rxDropped() == 100 - (xShell::kRx - 1), "a burst past the 64 byte ring: the rest dropped and counted");
    r.uart.type("\x03");
    r.run();
}

static void logs() {
    std::printf("log\n");
    Rig r;
    for (int i = 1; i <= 12; ++i) {
        char line[32];
        std::snprintf(line, sizeof line, "%d 0 tag line %d\r\n", i, i);
        r.log.append(line, std::strlen(line));
    }
    std::string out = r.cmd("log 3");
    check(has(out, "log 3\r\n10 0 tag line 10\r\n11 0 tag line 11\r\n12 0 tag line 12\r\n> "), "the last n, oldest first");
    out = r.cmd("log");
    check(has(out, "5 0 tag line 5\r\n") && has(out, "12 0 tag line 12\r\n> ") && out.find("4 0 tag") == std::string::npos,
          "default 10, but no more than kept (8)");
    check(has(r.cmd("log x"), "log [n]: n a whole number") && has(r.cmd("log 0"), "whole number"), "a bad count");
    // A listing much longer than the output ring, the UART stuck: it waits
    // for room a line at a time.
    static xLogLines<32, 60> big;
    for (int i = 1; i <= 32; ++i) {
        char line[64];
        std::snprintf(line, sizeof line, "%02d 0 tag a line of fifty characters or so ......\n", i);
        big.append(line, std::strlen(line));
    }
    FakeTags tags;
    xHmi hmi(plant_hmi, tags);
    SlowUart u(nullptr);
    xShell sb(u, hmi, &big);
    sb.begin();
    u.stuck = true;
    u.type("log 32\r");
    for (int i = 0; i < 5; ++i) sb.poll(0);
    check(sb.dropped() == 0, "log 32 (1.6 KB) with the UART stuck: nothing dropped");
    u.stuck = false;
    u.autoFinish = true;
    for (int i = 0; i < 50; ++i) { sb.poll(0); u.finish(); }
    check(has(u.wire, "01 0 tag a line") && has(u.wire, "32 0 tag a line of fifty characters or so ......\r\n> ") &&
          sb.dropped() == 0, "then every line");

    SlowUart u2(nullptr);
    u2.autoFinish = true;
    xShell s(u2, hmi);
    s.begin();
    SlowUart& uu = u2;
    uu.type("log\r");
    s.poll(0);
    uu.finish();
    check(has(uu.wire, "no log"), "no log given");
}

static void stuckUart() {
    std::printf("a stuck UART\n");
    Rig r;
    r.uart.stuck = true;
    for (int i = 0; i < 30; ++i) { r.uart.type("help\r"); r.shell.poll(r.now); }
    check(r.shell.dropped() > 0, "output that doesn't fit: dropped and counted");
    r.uart.stuck = false;
    r.uart.wire.clear();
    r.run();
    check(!r.uart.wire.empty() && r.cmd("get tank.level").find("tank.level = 72.5") != std::string::npos,
          "the UART back: the shell carries on");
}

int main() {
    commands();
    setting();
    pins();
    editing();
    logs();
    stuckUart();
    std::printf("\n%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
