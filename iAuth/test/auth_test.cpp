// auth_test: iAuth's PBKDF2, user table, password check and lockout.
//
//   g++ -std=gnu++14 -Wall -Wextra -IiAuth/inc -IiRadio/crypto/inc iAuth/test/auth_test.cpp iAuth/src/*.cpp -o auth_test
//
// PBKDF2-HMAC-SHA256: RFC 7914 section 11's first vector (its first 32
// bytes), and values printed by Python's hashlib.pbkdf2_hmac (OpenSSL's
// implementation) for the rest.
#include <stdio.h>
#include <string.h>
#include "AuthUser.h"
#include "PasswordCheck.h"
#include "Pbkdf2.h"
#include "UserTable.h"
#include "iUserStore.h"

using namespace auth;

static int g_fail = 0, g_checks = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_fail; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static void fromHex(const char* h, uint8_t* out) {
    for (size_t i = 0; h[2 * i]; ++i) {
        unsigned v;
        sscanf(h + 2 * i, "%2x", &v);
        out[i] = (uint8_t)v;
    }
}
static bool pbkdf2Is(const void* pw, size_t pwLen, const uint8_t* salt, size_t saltLen, uint32_t c, const char* hex) {
    uint8_t want[32], got[32];
    fromHex(hex, want);
    if (!pbkdf2Sha256(pw, pwLen, salt, saltLen, c, got)) return false;
    return memcmp(want, got, 32) == 0;
}

// A counting "random" source, so salts are known and differ.
static uint8_t g_next = 1;
static bool countingRandom(uint8_t* out, size_t len, void*) {
    for (size_t i = 0; i < len; ++i) out[i] = g_next++;
    return true;
}
static bool noRandom(uint8_t*, size_t, void*) { return false; }

static User mk(const char* name, Role role, const char* pw, uint32_t it = 1000) {
    User u;
    bool ok = makeUser(name, role, pw, it, countingRandom, nullptr, u);
    CHECK(ok);
    return u;
}

static void testPbkdf2() {
    const uint8_t s0[] = {'s', 'a', 'l', 't'};
    CHECK(pbkdf2Is("passwd", 6, s0, 4, 1, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"));   // RFC 7914
    const uint8_t s1[] = {'N', 'a', 'C', 'l'};
    CHECK(pbkdf2Is("Password", 8, s1, 4, 80000, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"));
    CHECK(pbkdf2Is("password", 8, s0, 4, 4096, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
    char longPw[100];
    memset(longPw, 'x', sizeof longPw);   // longer than a block: hashed first
    uint8_t s2[16];
    for (int i = 0; i < 16; ++i) s2[i] = (uint8_t)i;
    CHECK(pbkdf2Is(longPw, sizeof longPw, s2, 16, 1000, "7361429554ed1659d8d9e8f94f65ff15798a3c4739b530e00d68a5c95540dab2"));
    uint8_t z[16] = {0};
    CHECK(pbkdf2Is("", 0, z, 16, 20000, "ce6c84ebad8fc5085d96dcc62ec1e539813256bdb7e4b47ebeaac7edfb96334c"));

    // stepped: the same result whatever the step size; result() refused until done
    uint8_t s3[16];
    for (int i = 0; i < 16; ++i) s3[i] = (uint8_t)(16 + i);
    uint8_t want[32];
    fromHex("db2e922c0c1b0bd7c963da34574c4e284f7b9754040f67007752793453335a31", want);
    static const uint32_t kSteps[] = {1u, 7u, 256u, 999u, 1000u, 5000u};
    for (uint32_t step : kSteps) {
        Pbkdf2 h;
        CHECK(h.start("correct horse", 13, s3, 16, 1000));
        uint8_t got[32];
        CHECK(!h.result(got) || step >= 1000);
        uint32_t calls = 0;
        while (!h.step(step)) ++calls;
        CHECK(calls == (999 + step - 1) / step - 1 || (step >= 999 && calls == 0));
        CHECK(h.result(got) && memcmp(got, want, 32) == 0);
        CHECK(h.step(1));   // done stays done
    }
    Pbkdf2 h;
    CHECK(!h.start("x", 1, s3, 16, 0));
    uint8_t big[65] = {0};
    CHECK(!h.start("x", 1, big, 65, 1));
    CHECK(!h.step(1));
}

static void testRules() {
    CHECK(validName("admin"));
    CHECK(validName("a.b-c_d@e"));
    CHECK(validName("1234567890123456789012345678901"));      // 31
    CHECK(!validName("12345678901234567890123456789012"));    // 32
    CHECK(!validName(""));
    CHECK(!validName(nullptr));
    CHECK(!validName("ann smith"));
    CHECK(!validName("a\"b"));
    CHECK(!validName("a\\b"));
    CHECK(!validName("caf\xc3\xa9"));
    CHECK(validPassword("12345678"));
    CHECK(validPassword("pass word with spaces ~!"));
    CHECK(!validPassword("1234567"));
    CHECK(!validPassword("tab\there1"));
    CHECK(!validPassword(nullptr));
    char p63[64], p64[65];
    memset(p63, 'a', 63); p63[63] = 0;
    memset(p64, 'a', 64); p64[64] = 0;
    CHECK(validPassword(p63));
    CHECK(!validPassword(p64));
    CHECK(roleFromName("admin") == Role::Admin && roleFromName("viewer") == Role::Viewer &&
          roleFromName("operator") == Role::Operator && roleFromName("root") == Role::None);
    CHECK(!strcmp(roleName(Role::Operator), "operator"));
}

static void testMakeUser() {
    User u;
    CHECK(!makeUser("ann", Role::Admin, "short", 1000, countingRandom, nullptr, u));
    CHECK(!makeUser("an n", Role::Admin, "longenough", 1000, countingRandom, nullptr, u));
    CHECK(!makeUser("ann", Role::None, "longenough", 1000, countingRandom, nullptr, u));
    CHECK(!makeUser("ann", Role::Admin, "longenough", 999, countingRandom, nullptr, u));
    CHECK(!makeUser("ann", Role::Admin, "longenough", 1000, noRandom, nullptr, u));
    CHECK(!makeUser("ann", Role::Admin, "longenough", 1000, nullptr, nullptr, u));
    g_next = 1;
    CHECK(makeUser("ann", Role::Admin, "longenough", 1000, countingRandom, nullptr, u));
    // the same as web_user.py would make: PBKDF2(password, salt 01..10, 1000)
    uint8_t want[32];
    CHECK(pbkdf2Sha256("longenough", 10, u.salt, 16, 1000, want));
    CHECK(!memcmp(want, u.hash, 32) && u.salt[0] == 1 && u.salt[15] == 16);
    CHECK(!strcmp(u.name, "ann") && u.role == Role::Admin && u.iterations == 1000);
}

static void testTable() {
    UserTable t;
    CHECK(t.empty() && t.admins() == 0);
    const uint32_t g0 = t.generation();
    User a = mk("admin", Role::Admin, "adminpass");
    User b = mk("bob", Role::Operator, "bobpassword");
    CHECK(t.add(a) == UserTable::Result::Ok);
    CHECK(t.generation() != g0);
    CHECK(t.add(a) == UserTable::Result::Exists);
    CHECK(t.add(b) == UserTable::Result::Ok);
    CHECK(t.size() == 2 && t.admins() == 1 && t.find("bob") && !t.find("Bob") && !t.find(nullptr));
    User bad = b;
    bad.role = Role::None;
    strcpy(bad.name, "carl");
    CHECK(t.add(bad) == UserTable::Result::BadRole);
    bad = b;
    strcpy(bad.name, "c d");
    CHECK(t.add(bad) == UserTable::Result::BadName);
    bad = b;
    memset(bad.name, 'x', sizeof bad.name);   // no NUL
    CHECK(t.add(bad) == UserTable::Result::BadName);
    bad = b;
    strcpy(bad.name, "carl");
    bad.iterations = 10;
    CHECK(t.add(bad) == UserTable::Result::BadEntry);

    // the last admin stays
    CHECK(t.remove("admin") == UserTable::Result::LastAdmin);
    User demoted = a;
    demoted.role = Role::Viewer;
    CHECK(t.replace(demoted) == UserTable::Result::LastAdmin);
    CHECK(t.remove("nobody") == UserTable::Result::NotFound);
    User b2 = b;
    b2.role = Role::Admin;
    CHECK(t.replace(b2) == UserTable::Result::Ok && t.admins() == 2);
    CHECK(t.replace(demoted) == UserTable::Result::Ok && t.admins() == 1);
    CHECK(t.remove("admin") == UserTable::Result::Ok && t.size() == 1);
    CHECK(t.remove("bob") == UserTable::Result::LastAdmin);
    User ghost = a;
    strcpy(ghost.name, "ghost");
    CHECK(t.replace(ghost) == UserTable::Result::NotFound);

    // full
    UserTable f;
    char name[8];
    for (int i = 0; i < UserTable::kMaxUsers; ++i) {
        User u = a;
        snprintf(name, sizeof name, "u%d", i);
        strcpy(u.name, name);
        CHECK(f.add(u) == UserTable::Result::Ok);
    }
    User u = a;
    strcpy(u.name, "one-more");
    CHECK(f.add(u) == UserTable::Result::Full);
    CHECK(!strcmp(UserTable::resultText(UserTable::Result::LastAdmin), "the last admin"));
}

static void testBlob() {
    UserTable t;
    User a = mk("admin", Role::Admin, "adminpass");
    User b = mk("bob", Role::Viewer, "bobpassword");
    t.add(a);
    t.add(b);
    uint8_t buf[UserTable::kMaxBlob];
    const size_t n = t.encode(buf, sizeof buf);
    CHECK(n == UserTable::kHeader + 2 * UserTable::kEntry + UserTable::kCheck);
    CHECK(UserTable::kEntry == 85 && UserTable::kMaxBlob == 1376);
    CHECK(t.encode(buf, n - 1) == 0);
    CHECK(!memcmp(buf, "AUTH", 4) && buf[4] == 1 && buf[5] == 2);
    // little-endian iterations (1000 = E8 03 00 00) after name and role
    const uint8_t* e = buf + UserTable::kHeader;
    CHECK(e[32] == (uint8_t)Role::Admin && e[33] == 0xE8 && e[34] == 0x03 && e[35] == 0 && e[36] == 0);

    UserTable r;
    CHECK(r.decode(buf, n) == UserTable::Decode::Ok);
    CHECK(r.size() == 2 && r.find("bob") && !memcmp(r.find("bob"), &b, sizeof b) && r.find("admin")->role == Role::Admin);

    // an empty table round-trips (a device after every user was... can't be: last admin; but a cleared one)
    UserTable empty;
    uint8_t eb[32];
    const size_t en = empty.encode(eb, sizeof eb);
    CHECK(en == 16);
    UserTable r2;
    r2.add(a);
    CHECK(r2.decode(eb, en) == UserTable::Decode::Ok && r2.empty());

    // every single bit flipped is refused, and the table is kept as it was
    int refused = 0;
    for (size_t i = 0; i < n; ++i)
        for (int bit = 0; bit < 8; ++bit) {
            buf[i] ^= (uint8_t)(1 << bit);
            refused += r.decode(buf, n) == UserTable::Decode::Corrupt;
            buf[i] ^= (uint8_t)(1 << bit);
        }
    CHECK(refused == (int)(n * 8));
    CHECK(r.size() == 2 && r.find("bob"));
    CHECK(r.decode(buf, n - 1) == UserTable::Decode::Corrupt);
    CHECK(r.decode(nullptr, n) == UserTable::Decode::Corrupt);

    // well-formed blobs that break the rules (the check value made right)
    auto reseal = [](uint8_t* p, size_t len) {
        uint8_t d[32];
        Sha256::hash(p, len - 8, d);
        memcpy(p + len - 8, d, 8);
    };
    uint8_t c[UserTable::kMaxBlob];
    memcpy(c, buf, n);
    memcpy(c + UserTable::kHeader + UserTable::kEntry, "admin", 6);   // a duplicate name
    reseal(c, n);
    CHECK(r.decode(c, n) == UserTable::Decode::Corrupt);
    memcpy(c, buf, n);
    c[UserTable::kHeader + 32] = (uint8_t)Role::Viewer;   // no admin left
    reseal(c, n);
    CHECK(r.decode(c, n) == UserTable::Decode::Corrupt);
    memcpy(c, buf, n);
    c[UserTable::kHeader + 10] = 'z';   // a byte after the name's NUL
    reseal(c, n);
    CHECK(r.decode(c, n) == UserTable::Decode::Corrupt);
    memcpy(c, buf, n);
    c[UserTable::kHeader + 32] = 7;   // no such role
    reseal(c, n);
    CHECK(r.decode(c, n) == UserTable::Decode::Corrupt);
    memcpy(c, buf, n);
    c[5] = 3;   // count says 3
    reseal(c, n);
    CHECK(r.decode(c, n) == UserTable::Decode::Corrupt);
    CHECK(r.size() == 2);
}

static bool runCheck(PasswordCheck& pc, const UserTable& t, const char* name, const char* pw, uint32_t* steps = nullptr) {
    pc.begin(t, name, pw);
    uint32_t n = 0;
    while (!pc.step(t, 100)) ++n;
    if (steps) *steps = n;
    return pc.ok();
}

static void testPasswordCheck() {
    UserTable t;
    t.add(mk("admin", Role::Admin, "adminpass", 1000));
    t.add(mk("op", Role::Operator, "operator1", 1000));
    PasswordCheck pc;
    CHECK(pc.state() == PasswordCheck::State::Idle && !pc.step(t, 1));
    uint32_t sOk = 0, sWrong = 0, sUnknown = 0;
    CHECK(runCheck(pc, t, "admin", "adminpass", &sOk) && pc.role() == Role::Admin && !strcmp(pc.name(), "admin"));
    CHECK(runCheck(pc, t, "op", "operator1") && pc.role() == Role::Operator);
    CHECK(!runCheck(pc, t, "admin", "adminpasS", &sWrong) && pc.role() == Role::None);
    CHECK(!runCheck(pc, t, "op", "adminpass"));
    CHECK(!runCheck(pc, t, "admin", ""));
    CHECK(!runCheck(pc, t, "admin", nullptr));
    // an unknown name costs the default iterations (20000), never less than a real user
    CHECK(!runCheck(pc, t, "nobody", "adminpass", &sUnknown) && pc.state() == PasswordCheck::State::Refused);
    CHECK(sOk == sWrong && sUnknown >= sOk && sUnknown == (kDefaultIterations - 1 + 99) / 100 - 1);
    // a stand-in user's zero hash can't be matched by anything
    CHECK(!runCheck(pc, t, "nobody", ""));

    // the user's entry changed while checking: refused, and said so
    pc.begin(t, "op", "operator1");
    pc.step(t, 10);
    User newer = mk("op", Role::Operator, "newpassword", 1000);
    CHECK(t.replace(newer) == UserTable::Result::Ok);
    while (!pc.step(t, 100)) {}
    CHECK(!pc.ok() && pc.changed());
    CHECK(!runCheck(pc, t, "op", "wrongpass1") && !pc.changed());    // a wrong password isn't "changed"
    // removed while checking: refused
    pc.begin(t, "op", "newpassword");
    t.remove("op");
    while (!pc.step(t, 100)) {}
    CHECK(!pc.ok() && pc.changed());
    t.add(newer);
    // another user changed meanwhile: no matter
    pc.begin(t, "op", "newpassword");
    t.add(mk("zed", Role::Viewer, "zedpass12", 1000));
    t.remove("zed");
    while (!pc.step(t, 100)) {}
    CHECK(pc.ok());
    // a role changed meanwhile (same password): the new role
    pc.begin(t, "op", "newpassword");
    User promoted = newer;
    promoted.role = Role::Admin;
    t.replace(promoted);
    while (!pc.step(t, 100)) {}
    CHECK(pc.ok() && pc.role() == Role::Admin);
    t.replace(newer);
    // hash() and finish(): the hashing touches no table
    pc.begin(t, "op", "newpassword");
    uint32_t n = 0;
    while (!pc.hash(100)) ++n;
    CHECK(n > 0 && pc.state() == PasswordCheck::State::Working && pc.hash(100));
    pc.finish(t);
    CHECK(pc.ok() && pc.role() == Role::Operator);
    pc.finish(t);                                    // again: nothing
    CHECK(pc.ok());
    PasswordCheck early;
    early.begin(t, "op", "newpassword");
    early.finish(t);                                 // before the hash is done: nothing
    CHECK(early.state() == PasswordCheck::State::Working);
    CHECK(!runCheck(pc, t, "op", "operator1"));   // the old password is gone
    CHECK(runCheck(pc, t, "op", "newpassword"));
    pc.clear();
    CHECK(pc.state() == PasswordCheck::State::Idle && pc.role() == Role::None);
}

static void testLockout() {
    Lockout l;   // 3 failures, 30 s doubling to 15 min
    const uint32_t t0 = 0xFFFFF000u;   // near the wrap
    CHECK(!l.locked(t0));
    l.failed(t0);
    l.failed(t0);
    CHECK(!l.locked(t0) && l.failures() == 2);
    l.failed(t0);
    CHECK(l.locked(t0) && l.remainingMs(t0) == 30000 && l.locked(t0 + 29999) && !l.locked(t0 + 30000));
    l.failed(t0 + 30000);
    CHECK(l.remainingMs(t0 + 30000) == 60000);
    for (int i = 0; i < 10; ++i) l.failed(t0 + 100000);
    CHECK(l.remainingMs(t0 + 100000) == 15u * 60u * 1000u);
    l.succeeded();
    CHECK(!l.locked(t0 + 100000) && l.failures() == 0);
    Lockout::Config c;
    c.maxFailures = 1;
    c.lockoutMs = 5;
    Lockout z(c);
    z.failed((uint32_t)-5);   // ends exactly at 0
    CHECK(z.locked((uint32_t)-5) && z.locked((uint32_t)-1));
    CHECK(!z.locked(1));
}

struct MemStore : iUserStore {
    uint8_t data[2000];
    size_t len = 0;
    Load mode = Load::Missing;      // what load() says when nothing is saved
    bool refuse = false;
    Load load(uint8_t* buf, size_t cap, size_t& n) override {
        if (mode != Load::Ok) return mode;
        if (len > cap) return Load::Failed;
        memcpy(buf, data, len);
        n = len;
        return Load::Ok;
    }
    bool save(const uint8_t* buf, size_t n) override {
        if (refuse || n > sizeof data) return false;
        memcpy(data, buf, n);
        len = n;
        mode = Load::Ok;
        return true;
    }
    bool erase() override { mode = Load::Missing; len = 0; return true; }
};

static bool allZero(const uint8_t* p, size_t n) { for (size_t i = 0; i < n; ++i) if (p[i]) return false; return true; }

static void testStore() {
    static uint8_t scratch[UserTable::kMaxBlob];
    MemStore st;
    UserTable t;
    User a = {};
    CHECK(makeUser("admin", Role::Admin, "password1", kMinIterations, [](uint8_t* o, size_t n, void*) { memset(o, 7, n); return true; }, nullptr, a));
    t.add(a);
    CHECK(loadUsers(t, st, scratch, sizeof scratch) == iUserStore::Load::Missing && t.empty());
    t.add(a);
    CHECK(saveUsers(t, st, scratch, sizeof scratch) && allZero(scratch, sizeof scratch));
    CHECK(!saveUsers(t, st, scratch, 50));                 // too small to encode
    st.refuse = true;
    CHECK(!saveUsers(t, st, scratch, sizeof scratch));
    st.refuse = false;
    UserTable r;
    CHECK(loadUsers(r, st, scratch, sizeof scratch) == iUserStore::Load::Ok && r.size() == 1 && r.find("admin"));
    CHECK(allZero(scratch, sizeof scratch));
    st.data[20] ^= 1;                                      // corrupt: refused and cleared
    CHECK(loadUsers(r, st, scratch, sizeof scratch) == iUserStore::Load::Failed && r.empty());
    st.data[20] ^= 1;
    CHECK(loadUsers(r, st, scratch, 100) == iUserStore::Load::Failed && r.empty());    // too long for cap
    CHECK(loadUsers(r, st, nullptr, 0) == iUserStore::Load::Failed);
    st.mode = iUserStore::Load::Failed;
    r.add(a);
    CHECK(loadUsers(r, st, scratch, sizeof scratch) == iUserStore::Load::Failed && r.empty());
}

int main() {
    testPbkdf2();
    testRules();
    testMakeUser();
    testTable();
    testBlob();
    testPasswordCheck();
    testLockout();
    testStore();
    printf("auth_test: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
