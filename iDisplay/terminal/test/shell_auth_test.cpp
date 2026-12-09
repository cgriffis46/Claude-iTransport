/*
 * shell_auth_test.cpp
 *
 * Host test for xShell's logins (iAuth) over the example HMI
 * (hmi/examples/plant.json): the first admin made at the terminal, logins,
 * the lockout, roles in place of PINs, passwd and the user commands, idle
 * logout, a user removed while logged in, a store that refuses or can't be
 * read, the table's lock, and that no password is left anywhere in the
 * shell, its scratch or the store. GEN is hmi_gen.py's output (python3
 * hmi_gen.py plant.json --samples --out-dir GEN), ID the iDisplay folder,
 * IT itransport, IA iAuth, IR iRadio:
 *
 *   g++ -std=c++17 -Wall -Wextra -IGEN -I$ID/inc -I$ID/gui/inc -I$ID/hmi/inc -I$ID/terminal/inc \
 *       -I$IT/inc -I$IA/inc -I$IR/crypto/inc shell_auth_test.cpp GEN/plant_hmi.cpp $ID/terminal/src/x*.cpp \
 *       $ID/hmi/src/x*.cpp $ID/gui/src/x*.cpp $ID/src/[iMFx]*.cpp $IA/src/*.cpp -o shell_auth_test
 */

#include <cstring>
#include "TermSim.h"
#include "xShell.h"
#include "plant_hmi.h"
#include "plant_hmi_samples.h"

using namespace idisplay;

class FakeTags : public iTagSource {
public:
    struct Tag { std::string name; bool isBool; double value; };
    std::vector<Tag> tags;
    void loadSamples() {
        for (const plant_hmi_sample* s = plant_hmi_samples; s->tag; ++s) tags.push_back(Tag{s->tag, s->isBool, s->value});
    }
    Tag* get(const char* name) { for (Tag& t : tags) if (t.name == name) return &t; return nullptr; }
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
        if (h < 0 || (size_t)h >= tags.size() || v.kind == xTagValue::Kind::None) return false;
        tags[h].isBool = v.kind == xTagValue::Kind::Bool;
        tags[h].value = v.kind == xTagValue::Kind::Bool ? (v.b ? 1 : 0) : v.number;
        return true;
    }
};

struct MemStore : auth::iUserStore {
    uint8_t data[2000] = {};
    size_t len = 0;
    Load mode = Load::Missing;
    bool refuse = false;
    int saves = 0;
    Load load(uint8_t* buf, size_t cap, size_t& n) override {
        if (mode != Load::Ok) return mode;
        if (len > cap) return Load::Failed;
        memcpy(buf, data, len);
        n = len;
        return Load::Ok;
    }
    bool save(const uint8_t* buf, size_t n) override {
        ++saves;
        if (refuse || n > sizeof data) return false;
        memcpy(data, buf, n);
        len = n;
        mode = Load::Ok;
        return true;
    }
    bool erase() override { mode = Load::Missing; len = 0; return true; }
};

static uint32_t g_rand = 1;
static bool g_noRandom = false;
static bool fakeRandom(uint8_t* out, size_t n, void*) {
    if (g_noRandom) return false;
    for (size_t i = 0; i < n; ++i) { g_rand = g_rand * 1103515245u + 12345u; out[i] = (uint8_t)(g_rand >> 16); }
    return true;
}

// The table's lock: never taken twice, always given back.
struct LockCount { int depth = 0, taken = 0, nested = 0; };
static void lockFn(void* c) { LockCount* l = (LockCount*)c; if (l->depth++) ++l->nested; ++l->taken; }
static void unlockFn(void* c) { LockCount* l = (LockCount*)c; --l->depth; }

struct Audit { int calls = 0; xHmiLevel level = xHmiLevel::None; };
static void audit(const char*, const xTagValue&, const xTagValue&, bool, xHmiLevel l, void* ctx) {
    Audit* a = (Audit*)ctx;
    ++a->calls;
    a->level = l;
}

static bool has(const std::string& s, const char* part) {
    const bool ok = s.find(part) != std::string::npos;
    if (!ok) std::printf("        \"%s\" not in:\n%s\n", part, s.c_str());
    return ok;
}
static bool lacks(const void* p, size_t n, const char* secret) {
    return memmem(p, n, secret, strlen(secret)) == nullptr;
}

struct Rig {
    FakeTags tags;
    xHmi hmi{plant_hmi, tags};
    SlowUart uart{nullptr};
    xLogLines<8, 40> log;
    xShell shell{uart, hmi, &log, "plant"};
    auth::UserTable& users;
    MemStore& store;
    uint8_t scratch[auth::UserTable::kMaxBlob];
    LockCount lk;
    Audit au;
    uint32_t now = 1000;
    int lastPolls = 0;
    Rig(auth::UserTable& t, MemStore& s, auth::iUserStore::Load loaded, uint32_t iterations = auth::kMinIterations)
        : users(t), store(s) {
        tags.loadSamples();
        hmi.setAudit(audit, &au);
        hmi.setPin(xHmiLevel::Operator, "1111");
        xShellAuth a;
        a.users = &users;
        a.store = &store;
        a.loaded = loaded;
        a.scratch = scratch;
        a.scratchCap = sizeof scratch;
        a.random = fakeRandom;
        a.iterations = iterations;
        a.lock = lockFn;
        a.unlock = unlockFn;
        a.lockCtx = &lk;
        uart.autoFinish = true;
        shell.setAuth(a);
        shell.begin();
        run();
    }
    // Polls until the shell is idle (hashing included); counts the polls.
    void run() {
        lastPolls = 0;
        for (int i = 0; i < 20000; ++i) {
            shell.poll(now);
            uart.finish();
            ++lastPolls;
            if (!shell.hashing() && i > 3) break;
        }
    }
    std::string cmd(const char* line) {
        uart.wire.clear();
        uart.type(line);
        uart.type("\r");
        run();
        return uart.wire;
    }
};

static void makeAdmin(Rig& r, const char* name, const char* pw) {
    r.cmd(name);
    r.cmd(pw);
    r.cmd(pw);
}

static void setup() {
    std::printf("the first admin\n");
    auth::UserTable t;
    MemStore st;
    Rig r(t, st, auth::iUserStore::Load::Missing);
    check(r.uart.wire == "\r\nplant shell: no users yet: make the first admin\r\nadmin name: ", "greeting asks for the first admin");
    check(has(r.cmd("tags"), "password: ") && t.empty(), "a command at the name prompt is taken as a name: nothing runs");
    r.uart.type("\x03");
    r.run();
    check(has(r.cmd("bad name"), "a name is 1 to 31 characters") && has(r.uart.wire, "admin name: "), "a bad name: asked again");
    std::string out = r.cmd("root");
    check(has(out, "root\r\npassword: "), "a good name: the password asked for");
    out = r.cmd("short");
    check(has(out, "*****\r\n") && has(out, "8 to 63") && has(out, "password: "),
          "a short password: echoed as stars, asked again");
    check(r.uart.wire.find("short\r") == std::string::npos, "...never echoed as typed");
    out = r.cmd("correct horse");
    check(has(out, "*************\r\nagain: "), "then again");
    out = r.cmd("correct horsf");
    check(has(out, "the two differ") && has(out, "password: "), "they differ: the password asked again");
    r.cmd("correct horse");
    out = r.cmd("correct horse");
    check(r.lastPolls > 4 && has(out, "admin root made\r\nlogged in: root, admin\r\nroot> "),
          "the same: hashed over several polls, made, logged in");
    check(t.size() == 1 && t.find("root") && t.find("root")->role == auth::Role::Admin && st.saves == 1,
          "in the table as an admin, and saved");
    check(lacks(st.data, sizeof st.data, "correct horse") && lacks(&r.shell, sizeof r.shell, "correct horse") &&
          lacks(r.scratch, sizeof r.scratch, "correct horse"), "the password is nowhere: not stored, not in the shell or its scratch");
    check(lacks(&r.shell, sizeof r.shell, "correct horsf") && lacks(&r.shell, sizeof r.shell, "short\0"),
          "nor the mistyped ones");
    auth::UserTable back;
    check(auth::loadUsers(back, st, r.scratch, sizeof r.scratch) == auth::iUserStore::Load::Ok && back.size() == 1,
          "the store loads back");
    check(r.lk.depth == 0 && r.lk.nested == 0 && r.lk.taken > 0, "the table's lock: taken, never nested, given back");

    // No random numbers: no user made.
    auth::UserTable t2;
    MemStore st2;
    Rig r2(t2, st2, auth::iUserStore::Load::Missing);
    g_noRandom = true;
    r2.cmd("root");
    r2.cmd("password1");
    out = r2.cmd("password1");
    g_noRandom = false;
    check(has(out, "no random numbers") && t2.empty() && st2.saves == 0 && has(out, "admin name: "), "no random numbers: nothing made");

    // The store refuses: nothing made, still setting up.
    auth::UserTable t3;
    MemStore st3;
    st3.refuse = true;
    Rig r3(t3, st3, auth::iUserStore::Load::Missing);
    makeAdmin(r3, "root", "password1");
    check(has(r3.uart.wire, "not saved") && t3.empty() && r3.shell.user() == nullptr && has(r3.uart.wire, "admin name: "),
          "a store that refuses: no admin, asked again");
    st3.refuse = false;
    makeAdmin(r3, "root", "password1");
    check(r3.shell.user() && !strcmp(r3.shell.user(), "root"), "then it takes it");
}

// A table with root (admin), op (operator) and view (viewer).
static void threeUsers(auth::UserTable& t, MemStore& st, uint32_t it = auth::kMinIterations) {
    auth::User u;
    auth::makeUser("root", auth::Role::Admin, "rootpass1", it, fakeRandom, nullptr, u);  t.add(u);
    auth::makeUser("op", auth::Role::Operator, "oppass123", it, fakeRandom, nullptr, u);  t.add(u);
    auth::makeUser("view", auth::Role::Viewer, "viewpass1", it, fakeRandom, nullptr, u); t.add(u);
    uint8_t buf[auth::UserTable::kMaxBlob];
    auth::saveUsers(t, st, buf, sizeof buf);
    st.saves = 0;
}

static void login(Rig& r, const char* name, const char* pw) { r.cmd(name); r.cmd(pw); }

static void logins() {
    std::printf("logins and the lockout\n");
    auth::UserTable t;
    MemStore st;
    threeUsers(t, st);
    Rig r(t, st, auth::iUserStore::Load::Ok);
    check(r.uart.wire == "\r\nplant shell: log in\r\nlogin: ", "greeting asks to log in");
    char cmdLine[] = "tags";
    r.uart.wire.clear();
    r.shell.execute(cmdLine, r.now);
    r.run();
    check(has(r.uart.wire, "log in first"), "no command runs before a login");
    check(r.cmd("") == "\r\nlogin: ", "an empty name: asked again");
    check(has(r.cmd("op"), "op\r\npassword: "), "a name, then the password");
    std::string out = r.cmd("wrongpass");
    check(has(out, "*********\r\nlogin incorrect\r\nlogin: ") && r.shell.user() == nullptr, "a wrong password");
    login(r, "nobody", "oppass123");
    check(has(r.uart.wire, "login incorrect\r\n"), "an unknown name: the same answer");
    login(r, "op", "rootpass1");
    check(has(r.uart.wire, "login incorrect: locked out"), "the third wrong: locked out");
    check(has(r.cmd("op"), "locked out: try again in 30 s") && has(r.uart.wire, "login: "), "the name refused while locked out");
    r.now += 29999;
    check(has(r.cmd("op"), "try again in 1 s"), "29.999 s on: still");
    r.uart.type("\x03");
    r.now += 1;
    r.run();
    login(r, "op", "oppass123");
    check(has(r.uart.wire, "logged in: op, operator\r\nop> ") && !strcmp(r.shell.user(), "op") &&
          r.shell.role() == auth::Role::Operator, "then the right password logs in");
    check(has(r.cmd("whoami"), "op (operator)"), "whoami");
    check(has(r.cmd("logout"), "logged out\r\nlogin: ") && r.shell.user() == nullptr, "logout");
    check(has(r.cmd("tags"), "password: "), "after logout a line is a name again");
    r.uart.type("\x03");
    r.run();
    // Ctrl-C at the password: back to login, nothing kept.
    r.cmd("root");
    r.uart.type("rootpa\x03");
    r.run();
    check(has(r.uart.wire, "******^C\r\nlogin: ") && lacks(&r.shell, sizeof r.shell, "rootpa"), "Ctrl-C mid-password: dropped and wiped");

    // An unknown name costs what a known one does (same iterations).
    auth::UserTable t2;
    MemStore st2;
    threeUsers(t2, st2, auth::kDefaultIterations);
    Rig r2(t2, st2, auth::iUserStore::Load::Ok);
    r2.cmd("op");
    r2.cmd("wrongpass");
    const int known = r2.lastPolls;
    r2.cmd("nobody");
    r2.cmd("wrongpass");
    const int unknown = r2.lastPolls;
    check(known >= 80 && unknown >= 80 && (known > unknown ? known - unknown : unknown - known) <= 1,
          "an unknown name takes as many polls as a known one (20000 iterations, 250 a poll)");
    check(r2.lk.depth == 0 && r2.lk.nested == 0, "lock balanced");

    // Typing during the hash waits in the ring.
    r2.uart.wire.clear();
    r2.uart.type("op\r");
    r2.shell.poll(r2.now);
    r2.uart.type("oppass123\rwhoami\r");
    r2.run();
    check(has(r2.uart.wire, "logged in: op, operator"), "a password typed: hashing");
    r2.run();
    check(has(r2.uart.wire, "op (operator)"), "a command typed while hashing runs after it");
}

static void roles() {
    std::printf("roles instead of PINs\n");
    auth::UserTable t;
    MemStore st;
    threeUsers(t, st);
    Rig r(t, st, auth::iUserStore::Load::Ok);
    login(r, "view", "viewpass1");
    check(has(r.cmd("get tank.level"), "tank.level = 72.5"), "viewer: get");
    check(has(r.cmd("set pump1.enable off"), "set: needs operator") && r.tags.get("pump1.enable")->value == 1,
          "viewer: no set at all, even a field with no level");
    check(has(r.cmd("pin 1111"), "pin: not used with logins") && has(r.cmd("lock"), "not used"), "PINs aren't used");
    check(has(r.cmd("user list"), "user: needs admin"), "viewer: no user commands");
    std::string out = r.cmd("help");
    check(has(out, "user add <name> <role>") && out.find("pin <dddd>") == std::string::npos, "help lists the login commands");
    r.cmd("logout");
    login(r, "op", "oppass123");
    check(has(r.cmd("set tank.setpoint 80"), "written: tank.setpoint = 80.0") && r.au.level == xHmiLevel::Operator,
          "operator: an operator's field, audited at operator");
    check(has(r.cmd("set pump1.enable off"), "written"), "operator: a field with no level");
    check(has(r.cmd("set alarm.limit 95"), "alarm.limit: needs admin"), "operator: not an engineer's field");
    r.cmd("logout");
    login(r, "root", "rootpass1");
    check(has(r.cmd("set alarm.limit 95"), "written: alarm.limit = 95") && r.au.level == xHmiLevel::Engineer,
          "admin: an engineer's field, audited at engineer");
    out = r.cmd("user list");
    check(has(out, "root                 admin\r\n") && has(out, "op                   operator\r\n") &&
          has(out, "view                 viewer\r\nroot> "), "user list");
    check(has(r.cmd("frob"), "unknown command") && has(r.cmd("user frob"), "unknown command"), "unknown commands");
}

static void users() {
    std::printf("passwd and the user commands\n");
    auth::UserTable t;
    MemStore st;
    threeUsers(t, st);
    Rig r(t, st, auth::iUserStore::Load::Ok);
    login(r, "op", "oppass123");
    check(has(r.cmd("passwd"), "current password: "), "passwd asks for the current one");
    std::string out = r.cmd("wrongpass");
    check(has(out, "wrong password\r\nop> "), "a wrong current password: refused");
    r.cmd("passwd");
    r.cmd("oppass123");
    check(has(r.uart.wire, "new password: "), "the right one: a new one asked for");
    r.cmd("newpass12");
    out = r.cmd("newpass12");
    check(has(out, "password changed for op") && st.saves == 1, "changed and saved");
    r.cmd("logout");
    login(r, "op", "oppass123");
    check(has(r.uart.wire, "login incorrect"), "the old password no longer works");
    login(r, "op", "newpass12");
    check(r.shell.user() && r.shell.role() == auth::Role::Operator, "the new one does, the role kept");
    check(lacks(&r.shell, sizeof r.shell, "newpass12") && lacks(st.data, sizeof st.data, "newpass12"), "and isn't kept anywhere");
    r.cmd("logout");

    login(r, "root", "rootpass1");
    check(has(r.cmd("user add bad name x"), "too many words"), "five words");
    check(has(r.cmd("user add sam boss"), "a role is viewer, operator or admin"), "a bad role");
    check(has(r.cmd("user add op viewer"), "op: already a user"), "an existing name");
    check(has(r.cmd("user add sam operator"), "new password: "), "a new user: their password asked for");
    r.cmd("sampass12");
    out = r.cmd("sampass12");
    check(has(out, "added sam as operator") && t.find("sam") && t.find("sam")->role == auth::Role::Operator, "added");
    check(has(r.cmd("user passwd sam"), "new password: "), "user passwd: no current password for another user");
    r.cmd("sampass34");
    check(has(r.cmd("sampass34"), "password changed for sam"), "changed");
    check(has(r.cmd("user passwd ghost"), "no user ghost"), "no such user");
    check(has(r.cmd("user del root"), "the last admin can't be removed") && t.find("root"), "the last admin stays");
    check(has(r.cmd("user del ghost"), "no user ghost"), "del: no such user");
    st.refuse = true;
    const int saves = st.saves;
    check(has(r.cmd("user del view"), "not saved") && t.find("view"), "the store refuses a del: the table back as stored");
    r.cmd("user add tom viewer");
    r.cmd("tompass12");
    check(has(r.cmd("tompass12"), "not saved") && !t.find("tom") && st.saves == saves + 2, "or an add: nothing changed");
    st.refuse = false;
    check(has(r.cmd("user del view"), "removed view") && !t.find("view"), "removed");

    // Removed by someone else (the web server, later) while logged in.
    auth::User u;
    auth::makeUser("root2", auth::Role::Admin, "root2pass", auth::kMinIterations, fakeRandom, nullptr, u);
    t.add(u);
    r.cmd("logout");
    login(r, "sam", "sampass34");
    t.remove("sam");
    check(has(r.cmd("get tank.level"), "logged out: your user was removed\r\nlogin: ") && r.shell.user() == nullptr,
          "a user removed meanwhile: logged out at the next command");
    login(r, "root2", "root2pass");
    auth::User op = *t.find("op");
    (void)op;
    check(has(r.cmd("user del root2"), "removed root2\r\nlogged out: your user was removed"), "deleting yourself logs you out");
}

static void idle() {
    std::printf("idle logout\n");
    auth::UserTable t;
    MemStore st;
    threeUsers(t, st);
    Rig r(t, st, auth::iUserStore::Load::Ok);
    login(r, "op", "oppass123");
    r.now += 10u * 60u * 1000u - 1;
    r.run();
    check(r.shell.user() != nullptr, "just under 10 min: still logged in");
    r.cmd("whoami");
    r.now += 10u * 60u * 1000u - 1;
    r.run();
    check(r.shell.user() != nullptr, "counted from the last line");
    r.uart.wire.clear();
    r.now += 1;
    r.run();
    check(r.shell.user() == nullptr && has(r.uart.wire, "logged out (idle)\r\nlogin: "), "then logged out");
    r.cmd("op");
    r.uart.wire.clear();
    r.now += 10u * 60u * 1000u;
    r.run();
    check(has(r.uart.wire, "timed out\r\nlogin: "), "a half-done login times out too");
    r.uart.wire.clear();
    r.now += 10u * 60u * 1000u;
    r.run();
    check(r.uart.wire.empty(), "and nothing more at the login prompt");
}

static void broken() {
    std::printf("a store that can't be read\n");
    auth::UserTable t;
    MemStore st;
    st.mode = auth::iUserStore::Load::Failed;
    Rig r(t, st, auth::iUserStore::Load::Failed);
    check(has(r.uart.wire, "can't be read: no logins") && has(r.uart.wire, "login: "), "the greeting says so");
    check(has(r.cmd("root"), "no logins: the user store can't be read") && r.uart.wire.find("password:") == std::string::npos,
          "a name: refused, no password asked, no setup offered");

    auth::UserTable t2;
    MemStore st2;
    Rig r2(t2, st2, auth::iUserStore::Load::Ok);    // stored, but no users in it
    check(has(r2.uart.wire, "can't be read"), "an empty stored table: no setup either");

    auth::UserTable t3;
    MemStore st3;
    threeUsers(t3, st3);
    Rig r3(t3, st3, auth::iUserStore::Load::Missing);  // told Missing, but there are users
    check(has(r3.uart.wire, "shell: log in"), "users present: a login, never setup");

    // A shell given nothing at all.
    auth::UserTable t4;
    FakeTags tags;
    xHmi hmi(plant_hmi, tags);
    SlowUart u(nullptr);
    u.autoFinish = true;
    xShell s(u, hmi);
    xShellAuth a;
    a.users = &t4;
    s.setAuth(a);
    s.begin();
    s.poll(0);
    u.finish();
    check(has(u.wire, "can't be read"), "loaded left at its default (Failed): no logins");
}

// ---- Wi-Fi

struct FakeWifi : iWifiSetup {
    std::vector<xWifiNetwork> found;
    int scanState = -1;          // what scanResults() says: -2 running
    bool refuseScan = false, refuseSave = false, refuseForget = false, finishAtOnce = true;
    int scans = 0, saves = 0, forgets = 0;
    std::string ssid, pass;      // the last saved
    xWifiStatus st;
    bool startScan() override {
        if (refuseScan) return false;
        ++scans;
        scanState = finishAtOnce ? (int)found.size() : -2;
        return true;
    }
    int scanResults(xWifiNetwork* out, uint8_t max) override {
        if (scanState >= 0)
            for (size_t i = 0; i < found.size() && i < max; ++i) out[i] = found[i];
        return scanState;
    }
    bool save(const char* s, const char* p) override {
        ++saves;
        if (refuseSave) return false;
        ssid = s; pass = p;
        st.stored = true;
        strcpy(st.ssid, s);
        return true;
    }
    bool forget() override {
        ++forgets;
        if (refuseForget) return false;
        st = xWifiStatus();
        return true;
    }
    void status(xWifiStatus& out) override { out = st; }
    bool refuseAp = false;
    int aps = 0;
    bool startAccessPoint(char* s, char* p) override {
        ++aps;
        if (refuseAp) return false;
        strcpy(s, "L475-a1b2c3");
        strcpy(p, "x7Kp9mQr2wZt");
        st = xWifiStatus();
        st.accessPoint = true;
        strcpy(st.ssid, s);
        return true;
    }
    void add(const char* name, int8_t rssi, uint8_t ch, uint8_t sec) {
        xWifiNetwork w = {};
        strncpy(w.ssid, name, 32);
        w.rssi = rssi; w.channel = ch; w.security = sec;
        found.push_back(w);
    }
};

static void wifiWorld(FakeWifi& w) {
    w.found.clear();
    w.add("a,b \"c\"", -40, 11, 4);   // strongest first, as a setup gives them
    w.add("home", -50, 1, 3);
    w.add("cafe guest", -70, 6, 0);
    w.add("bell\x07", -80, 3, 1);
}

static void wifi() {
    std::printf("wifi\n");
    auth::UserTable t;
    MemStore st;
    threeUsers(t, st);
    Rig r(t, st, auth::iUserStore::Load::Ok);
    FakeWifi w;
    wifiWorld(w);
    login(r, "root", "rootpass1");
    check(has(r.cmd("wifi"), "unknown command"), "no setWifi(): no wifi commands");
    check(r.cmd("help").find("wifi") == std::string::npos, "nor in help");
    r.shell.setWifi(&w);
    check(has(r.cmd("help"), "wifi setup"), "with setWifi(): in help");
    check(has(r.cmd("wifi"), "no network stored\r\nroot> "), "wifi: the status");

    std::string out = r.cmd("wifi scan");
    check(has(out, "scanning...") && has(out, " 1  a,b \"c\"") && has(out, "-40") && has(out, "WPA/WPA2") &&
          has(out, " 2  home") && has(out, " 3  cafe guest") && has(out, "open") && has(out, " 4  bell?") &&
          has(out, "root> "), "wifi scan: numbered, as the setup gives them; a control byte as '?'");
    w.found.clear();
    for (int i = 0; i < 12; ++i) w.add(("net" + std::to_string(i)).c_str(), (int8_t)(-30 - i), 1, 3);
    out = r.cmd("wifi scan");
    check(has(out, "10  net9") && out.find("net10") == std::string::npos && has(out, "(2 more, weaker)"), "ten shown, the rest counted");
    wifiWorld(w);
    w.refuseScan = true;
    check(has(r.cmd("wifi scan"), "scan refused") , "refused: said so");
    w.refuseScan = false;
    w.finishAtOnce = false;
    out = r.cmd("wifi scan");
    check(out.find("root> ") == std::string::npos, "a scan running: no prompt yet");
    r.uart.wire.clear();
    r.now += xShell::kScanTimeoutMs;
    r.run();
    check(has(r.uart.wire, "scan failed\r\nroot> "), "no answer in kScanTimeoutMs: failed");
    w.scanState = -1;
    w.finishAtOnce = true;
    r.cmd("wifi scan");

    // join by number
    out = r.cmd("wifi join 2");
    check(has(out, "Wi-Fi password (empty: open): "), "join 2: the password asked for");
    out = r.cmd("correct horse");
    check(has(out, "*************\r\nsaved: joining home") && w.ssid == "home" && w.pass == "correct horse",
          "saved, the password echoed as stars");
    check(lacks(&r.shell, sizeof r.shell, "correct horse"), "and wiped from the shell");
    check(has(r.cmd("wifi"), "not joined (stored: home)"), "the status follows");
    w.st.joined = true; w.st.rssi = -51; strcpy(w.st.address, "192.168.1.20");
    check(has(r.cmd("wifi"), "joined home  -51 dBm  192.168.1.20"), "joined: RSSI and address");
    r.cmd("wifi join 1");
    out = r.cmd("short");
    check(has(out, "8 to 63 characters") && w.ssid == "home" && has(out, "root> "), "a short password refused, nothing saved");
    // 64 characters and Enter overflow the 64 byte ring if typed at once:
    // half, a poll, the rest (as a person types).
    auto typeLong = [&](const std::string& t) {
        r.uart.wire.clear();
        r.uart.type(t.substr(0, 32).c_str());
        r.run();
        r.uart.type(t.substr(32).c_str());
        r.uart.type("\r");
        r.run();
        return r.uart.wire;
    };
    r.cmd("wifi join 1");
    out = typeLong(std::string(64, 'g'));
    check(has(out, "8 to 63 characters"), "64 non-hex refused");
    r.cmd("wifi join 1");
    typeLong(std::string(64, 'a'));
    check(w.ssid == "a,b \"c\"" && w.pass == std::string(64, 'a'), "64 hex digits taken; an SSID with a comma and quotes");
    const int before = w.saves;
    out = r.cmd("wifi join 3");
    check(has(out, "saved: joining cafe guest") && w.saves == before + 1 && w.pass.empty(), "an open network: no password asked");
    check(has(r.cmd("wifi join 9"), "no such network"), "a number past the scan refused");
    check(has(r.cmd("wifi join x"), "no such network"), "not a number refused");

    // join by SSID
    check(has(r.cmd("wifi join"), "SSID: "), "join: the SSID asked for");
    out = r.cmd("my net 5");
    check(has(out, "my net 5\r\nWi-Fi password"), "typed SSID echoed (spaces kept)");
    r.cmd("password1");
    check(w.ssid == "my net 5" && w.pass == "password1", "saved");
    // The SSID was echoed, so it stays in the output ring until overwritten;
    // the password (stars on the wire) must be nowhere.
    check(lacks(&r.shell, sizeof r.shell, "password1"), "the password wiped from the shell after");
    r.cmd("wifi join");
    r.cmd("unique ssid 77");
    r.cmd("password2");
    for (int i = 0; i < 60; ++i) r.cmd("whoami");    // the echo pushed out of the output ring
    check(lacks(&r.shell, sizeof r.shell, "unique ssid 77") && lacks(&r.shell, sizeof r.shell, "password2"),
          "and the SSID it was for, once its echo is gone");
    r.cmd("wifi join");
    check(has(r.cmd(""), "cancelled") && w.ssid == "unique ssid 77", "an empty SSID cancels");
    r.cmd("wifi join");
    check(has(r.cmd(std::string(33, 's').c_str()), "1 to 32"), "an SSID over 32 refused");
    r.cmd("wifi join");
    r.cmd("x");
    r.uart.type("\x03");
    r.run();
    check(has(r.uart.wire, "^C") && w.ssid == "unique ssid 77", "Ctrl-C at the password: nothing saved");
    w.refuseSave = true;
    r.cmd("wifi join 2");
    check(has(r.cmd("password1"), "not saved: the store refused"), "the store refusing: said so");
    w.refuseSave = false;

    check(has(r.cmd("wifi forget"), "forgotten") && !w.st.stored, "forget");
    w.refuseForget = true;
    check(has(r.cmd("wifi forget"), "not removed"), "forget refused: said so");
    w.refuseForget = false;
    check(has(r.cmd("wifi bogus"), "wifi: status, scan"), "an unknown subcommand: the list");

    // the access point
    check(has(r.cmd("help"), "wifi ap "), "wifi ap in help");
    check(has(r.cmd("wifi ap"), "access point starting: L475-a1b2c3, password x7Kp9mQr2wZt\r\n"),
          "wifi ap: name and password shown");
    check(has(r.cmd("wifi"), "access point starting: L475-a1b2c3\r\n"), "status: starting");
    w.st.joined = true;
    strcpy(w.st.address, "192.168.10.1");
    check(has(r.cmd("wifi"), "access point L475-a1b2c3  192.168.10.1\r\n"), "status: up, with the address");
    w.refuseAp = true;
    check(has(r.cmd("wifi ap"), "no access point"), "refused: said so");
    w.refuseAp = false;
    w.st = xWifiStatus();

    // roles
    r.cmd("logout");
    login(r, "op", "oppass123");
    check(has(r.cmd("wifi"), "needs admin") && has(r.cmd("wifi scan"), "needs admin"), "operator: refused");
    r.cmd("logout");
    login(r, "view", "viewpass1");
    check(has(r.cmd("wifi forget"), "needs admin") && w.forgets == 2, "viewer: refused");
    check(has(r.cmd("wifi ap"), "needs admin") && w.aps == 2, "viewer: no access point");
    r.cmd("logout");
    login(r, "root", "rootpass1");

    // ---- the screen
    std::printf("wifi setup (the screen)\n");
    wifiWorld(w);
    w.st = xWifiStatus();
    out = r.cmd("wifi setup");
    check(r.shell.inScreen() && has(out, "\x1b[2J") && has(out, "Wi-Fi setup") && has(out, "no network stored") &&
          has(out, " > a,b \"c\"") && has(out, "   home") && has(out, "Esc leave"), "drawn: status, networks, the first picked");
    auto key = [&](const char* k) { r.uart.wire.clear(); r.uart.type(k); r.run(); r.now += 100; r.run(); return r.uart.wire; };
    out = key("\x1b[B");
    check(has(out, " > home") && has(out, "   a,b"), "Down: the next picked");
    out = key("\x1b[A\x1b[A");
    check(has(out, " > a,b"), "Up twice: stays at the top");
    out = key("\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B");
    check(has(out, " > bell?"), "Down past the end: stays at the last");
    key("\x1b[A\x1b[A\x1b[A");
    key("\x1b[B");
    out = key("\r");
    check(has(out, "network: home") && has(out, "password: _"), "Enter: the password asked for");
    out = key("secret pw");
    check(has(out, "password: *********_"), "typed as stars");
    check(out.find("secret") == std::string::npos, "never as typed");
    out = key("\x7f\x7f");
    check(has(out, "password: *******_"), "Backspace");
    out = key("pw\r");
    check(w.ssid == "home" && w.pass == "secret pw" && has(out, "saved: joining home") && has(out, "any key: back"),
          "Enter: saved, the message");
    check(lacks(&r.shell, sizeof r.shell, "secret pw"), "the password wiped from the shell");
    out = key("x");
    check(has(out, " > home") && has(out, "not joined (stored: home)"), "any key: the list again, the status updated");
    w.st.joined = true; w.st.rssi = -55; strcpy(w.st.address, "10.0.0.7");
    r.uart.wire.clear();
    r.now += xShell::kStatusMs;
    r.run();
    check(has(r.uart.wire, "joined home  -55 dBm  10.0.0.7"), "the status redrawn when it changes");
    r.uart.wire.clear();
    r.now += xShell::kStatusMs;
    r.run();
    check(r.uart.wire.empty(), "and not when it doesn't");

    out = key("t");
    check(has(out, "SSID: _"), "t: an SSID typed");
    key("lab net");
    out = key("\r");
    check(has(out, "network: lab net"), "Enter: its password");
    out = key("short\r");
    check(has(out, "8 to 63 characters") && w.ssid == "home", "a bad password: said so, nothing saved");
    key("x");
    key("t");
    out = key("\x1b");
    check(out.find("SSID:") == std::string::npos && has(out, " > "), "a lone Esc in the SSID: back to the list");
    key("\x1b[A\x1b[A\x1b[A");
    key("\x1b[B\x1b[B");
    const int savesBefore = w.saves;
    out = key("\r");
    check(w.saves == savesBefore + 1 && w.ssid == "cafe guest" && has(out, "saved: joining cafe guest"),
          "an open network: saved at once");
    key("x");
    w.finishAtOnce = false;
    out = key("r");
    check(has(out, "scanning...") && w.scans > 0, "r: scanning again");
    w.scanState = (int)w.found.size();
    r.run();
    r.now += 10;
    r.run();
    check(has(r.uart.wire, " > a,b"), "the results drawn when they come");
    w.finishAtOnce = true;
    out = key("f");
    check(has(out, "forgotten") && !w.st.stored, "f: forgotten");
    key("x");
    out = key("\x1b");
    check(!r.shell.inScreen() && has(out, "\x1b[2J") && has(out, "root> "), "Esc: back to the prompt");
    check(has(r.cmd("whoami"), "root (admin)"), "and commands work");

    r.cmd("wifi setup");
    r.uart.wire.clear();
    r.uart.type("\x03");
    r.run();
    check(!r.shell.inScreen() && has(r.uart.wire, "root> "), "Ctrl-C leaves too");
    r.cmd("wifi setup");
    r.now += 10u * 60u * 1000u;
    r.uart.wire.clear();
    r.run();
    check(!r.shell.inScreen() && r.shell.user() == nullptr && has(r.uart.wire, "logged out (idle)") &&
          r.uart.wire.find("\x1b[2J") < r.uart.wire.find("logged out (idle)"),
          "idle in the screen: logged out, the screen closed");
    login(r, "root", "rootpass1");
    r.cmd("wifi setup");
    key("\x1b[B\r");
    key("half typed");
    r.uart.wire.clear();
    r.now += 10u * 60u * 1000u;
    r.run();
    check(lacks(&r.shell, sizeof r.shell, "half typed") && w.ssid == "cafe guest", "a half typed password wiped at the idle logout");
    check(r.shell.dropped() == 0, "nothing dropped from the output");
}

int main() {
    setup();
    logins();
    roles();
    users();
    idle();
    broken();
    wifi();
    std::printf("\n%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
