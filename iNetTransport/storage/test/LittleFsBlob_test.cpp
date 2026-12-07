// Host test for LittleFsBlob, WifiSettings and LittleFsUserStore: small
// files saved whole on LittleFS on the simulated MX25R6435F (SimQspiChip),
// damaged files refused, and a power cut at every program and erase of a
// save leaving the old file or the new one, never Failed.
//
//   g++ -std=c++17 -DLFS_NO_MALLOC -Istorage/inc -Iinc -I../iAuth/inc -Itest/sim -I$LITTLEFS_DIR \
//       storage/test/LittleFsBlob_test.cpp storage/src/LittleFsBlob.cpp storage/src/LittleFsNor.cpp \
//       storage/src/QspiNorFlash.cpp ../iAuth/src/*.cpp $LITTLEFS_DIR/lfs.c $LITTLEFS_DIR/lfs_util.c -o LittleFsBlob_test
// (lfs.c compiled as C.)
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "LittleFsBlob.h"
#include "LittleFsUserStore.h"
#include "QspiNorFlash.h"
#include "SimQspiNor.h"
#include "UserTable.h"
#include "WifiSettings.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static uint64_t g_us = 0;
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
static void yieldFn(void*) { g_us += 100; }

struct CountLock : iLock {
    int depth = 0, most = 0, taken = 0;
    void lock() override { ++taken; if (++depth > most) most = depth; }
    void unlock() override { --depth; }
};

struct Rig {
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash;
    CountLock lock;
    LittleFsNor fs;
    static QspiNorFlash::Config qc() {
        QspiNorFlash::Config c;
        c.yield = yieldFn;
        c.now = clockFn;
        return c;
    }
    static LittleFsNor::Config lc(iLock* l) {
        LittleFsNor::Config c;
        c.lock = l;
        c.sectors = 32;
        return c;
    }
    Rig() : flash(bus, qc()), fs(flash, lc(&lock)) {}
    bool start() { return flash.begin() && fs.mount(); }
    bool restart() {
        fs.unmount();
        chip.powerOn();
        g_us += 1000;
        return start();
    }
    // A raw file, written past LittleFsBlob.
    uint8_t fbuf[LittleFsNor::kCacheBytes];
    struct lfs_file_config fcfg = {};
    int open(lfs_file_t& f, const char* path, int flags) {
        fcfg = {};
        fcfg.buffer = fbuf;
        return lfs_file_opencfg(fs.lfs(), &f, path, flags, &fcfg);
    }
    bool raw(const char* path, const std::vector<uint8_t>& d) {
        lfs_file_t f;
        if (open(f, path, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) != 0) return false;
        const bool ok = d.empty() || lfs_file_write(fs.lfs(), &f, d.data(), d.size()) == static_cast<lfs_ssize_t>(d.size());
        return lfs_file_close(fs.lfs(), &f) == 0 && ok;
    }
    std::vector<uint8_t> rawRead(const char* path) {
        lfs_file_t f;
        std::vector<uint8_t> d;
        if (open(f, path, LFS_O_RDONLY) != 0) return d;
        d.resize(static_cast<size_t>(lfs_file_size(fs.lfs(), &f)));
        if (!d.empty()) lfs_file_read(fs.lfs(), &f, d.data(), d.size());
        lfs_file_close(fs.lfs(), &f);
        return d;
    }
    bool exists(const char* path) {
        struct lfs_info i;
        return lfs_stat(fs.lfs(), path, &i) == 0;
    }
};

static std::vector<uint8_t> pattern(size_t n, uint8_t seed) {
    std::vector<uint8_t> v(n);
    for (size_t i = 0; i < n; ++i) v[i] = static_cast<uint8_t>(seed + i * 7 + (i >> 3));
    return v;
}

static void blob() {
    std::printf("LittleFsBlob\n");
    const uint8_t digits[] = "123456789";
    check(LittleFsBlob::crc32(digits, 9) == 0xCBF43926u, "CRC-32 of \"123456789\" is zlib's CBF43926");

    Rig r;
    check(r.start(), "mounted");
    LittleFsBlob b(r.fs, "/etc/test.bin");
    uint8_t buf[2048];
    size_t len = 99;
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Missing && len == 0, "nothing saved: Missing");
    check(b.erase(), "erase() of nothing: true");

    const auto a = pattern(1376, 1);
    const int lockBefore = r.lock.taken;
    check(b.save(a.data(), a.size()), "saved 1376 bytes (folders made)");
    check(r.lock.taken > lockBefore && r.lock.depth == 0, "under the file system's lock, released");
    check(r.exists("/etc/test.bin") && !r.exists("/etc/test.bin.new"), "the file, no .new left");
    check(r.rawRead("/etc/test.bin").size() == 1376 + LittleFsBlob::kHeader, "header + data on the flash");
    std::memset(buf, 0, sizeof buf);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok && len == a.size() && std::memcmp(buf, a.data(), len) == 0,
          "loaded back whole");
    check(b.load(buf, 1375, len) == LittleFsBlob::Load::Failed && len == 0, "cap a byte short: Failed");

    const auto c = pattern(10, 9);
    check(b.save(c.data(), c.size()) && b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok && len == 10 &&
              std::memcmp(buf, c.data(), 10) == 0,
          "a shorter save replaces it");
    check(b.save(nullptr, 0) && b.load(nullptr, 0, len) == LittleFsBlob::Load::Ok && len == 0, "an empty blob");

    check(r.restart(), "power cycled");
    check(b.save(a.data(), a.size()) && b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok && len == a.size(),
          "after a power cycle");

    // Damage, written past LittleFsBlob.
    std::vector<uint8_t> f = r.rawRead("/etc/test.bin");
    std::vector<uint8_t> d = f;
    d[LittleFsBlob::kHeader + 100] ^= 0x01;
    r.raw("/etc/test.bin", d);
    std::memset(buf, 0xEE, sizeof buf);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed && len == 0, "a bit flipped in the data: Failed");
    bool zeroed = true;
    for (size_t i = 0; i < a.size(); ++i) zeroed = zeroed && buf[i] == 0;
    check(zeroed, "and what was read is wiped from the caller's buffer");
    d = f; d[9] ^= 0x80;  // the CRC
    r.raw("/etc/test.bin", d);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "the CRC changed: Failed");
    d = f; d[0] = 'b';
    r.raw("/etc/test.bin", d);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "the magic wrong: Failed");
    d = f; d.pop_back();
    r.raw("/etc/test.bin", d);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "a byte short: Failed");
    d = f; d.push_back(0);
    r.raw("/etc/test.bin", d);
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "a byte too many: Failed");
    r.raw("/etc/test.bin", std::vector<uint8_t>(5, 0));
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "shorter than the header: Failed");
    r.raw("/etc/test.bin", {});
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "an empty file: Failed, not Missing");
    lfs_remove(r.fs.lfs(), "/etc/test.bin");
    lfs_mkdir(r.fs.lfs(), "/etc/test.bin");
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed, "a folder by that name: Failed");
    check(!b.save(c.data(), c.size()), "and save() refused");
    lfs_remove(r.fs.lfs(), "/etc/test.bin");

    // A stray .new (from a cut) is never loaded, and goes at the next save.
    r.raw("/etc/test.bin.new", pattern(300, 3));
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Missing, "a stray .new alone: still Missing");
    check(b.save(c.data(), c.size()) && !r.exists("/etc/test.bin.new") &&
              b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok && len == 10,
          "save() over a stray .new");
    r.raw("/etc/test.bin.new", pattern(300, 3));
    check(b.erase() && !r.exists("/etc/test.bin") && !r.exists("/etc/test.bin.new") &&
              b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Missing,
          "erase(): both gone, Missing");

    LittleFsBlob rel(r.fs, "etc/x");
    LittleFsBlob longPath(r.fs, ("/" + std::string(LittleFsBlob::kMaxPath, 'a')).c_str());
    LittleFsBlob nul(r.fs, nullptr);
    check(rel.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed && !rel.save(c.data(), 1) && !rel.erase(),
          "a relative path refused");
    check(longPath.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed && !longPath.save(c.data(), 1),
          "a path over kMaxPath refused");
    check(nul.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed && !nul.save(c.data(), 1), "no path refused");
    check(!b.save(nullptr, 5), "data nullptr with a length refused");

    LittleFsBlob deep(r.fs, "/a/b/c/d.bin");
    check(deep.save(c.data(), c.size()) && deep.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok, "nested folders made");

    r.fs.unmount();
    check(b.load(buf, sizeof buf, len) == LittleFsBlob::Load::Failed && !b.save(c.data(), 1) && !b.erase(),
          "not mounted: Failed / false (never Missing)");
    check(r.lock.depth == 0 && r.lock.most == 1, "the lock never nested or left held");

    // A full file system: save() false, the old file kept.
    Rig q;
    q.start();
    LittleFsBlob s(q.fs, "/s.bin");
    s.save(c.data(), c.size());
    LittleFsBlob filler(q.fs, "/filler.bin");
    std::vector<uint8_t> big(16 * 4096, 0x5A);
    size_t sz = big.size();
    while (sz > 4096 && !filler.save(big.data(), sz)) sz -= 4096;
    int added = 0;
    for (; added < 64; ++added) {
        LittleFsBlob more(q.fs, ("/more" + std::to_string(added)).c_str());
        if (!more.save(big.data(), 4096)) break;
    }
    const auto huge = pattern(40000, 4);
    check(!s.save(huge.data(), huge.size()), "no room: save() false");
    check(s.load(buf, sizeof buf, len) == LittleFsBlob::Load::Ok && len == 10 && std::memcmp(buf, c.data(), 10) == 0,
          "and the old file still loads");
    check(!q.exists("/s.bin.new"), "no .new left behind");
}

// A power cut at each program and erase of a save: afterwards the old
// contents or the new, never Failed (Missing only when there was no old).
static void powerCuts(bool first) {
    std::printf(first ? "power cuts during the first save\n" : "power cuts during a save over an old file\n");
    const auto oldData = pattern(1376, 11), newData = pattern(1200, 77);
    int old = 0, fresh = 0, missing = 0, bad = 0;
    long k = 0;
    for (;; ++k) {
        Rig r;
        if (!r.start()) { ++bad; break; }
        LittleFsBlob b(r.fs, "/etc/users");
        if (!first && !b.save(oldData.data(), oldData.size())) { ++bad; break; }
        r.chip.cutAfter = k;
        b.save(newData.data(), newData.size());
        const bool cut = r.chip.dead;
        if (!r.restart()) { ++bad; break; }
        uint8_t buf[2048];
        size_t len = 0;
        const LittleFsBlob::Load l = b.load(buf, sizeof buf, len);
        if (l == LittleFsBlob::Load::Ok && len == oldData.size() && !first && std::memcmp(buf, oldData.data(), len) == 0) ++old;
        else if (l == LittleFsBlob::Load::Ok && len == newData.size() && std::memcmp(buf, newData.data(), len) == 0) ++fresh;
        else if (l == LittleFsBlob::Load::Missing && first) ++missing;
        else {
            if (bad == 0) std::printf("    cut after %ld: load %d, %zu bytes\n", k, static_cast<int>(l), len);
            ++bad;
        }
        // And the next save works whatever the cut left.
        if (!b.save(newData.data(), newData.size()) || b.load(buf, sizeof buf, len) != LittleFsBlob::Load::Ok ||
            len != newData.size())
            ++bad;
        if (!cut) break;
    }
    char what[200];
    if (first)
        std::snprintf(what, sizeof what, "a cut at each of %ld points: Missing %d times, the new file %d, never Failed",
                      k, missing, fresh);
    else
        std::snprintf(what, sizeof what, "a cut at each of %ld points: the old file %d times, the new %d, never Failed",
                      k, old, fresh);
    check(bad == 0 && fresh > 0 && (first ? missing > 0 : old > 0) && k > 5, what);
}

static void wifi() {
    std::printf("WifiSettings\n");
    WifiSettings w;
    std::strcpy(w.ssid, "home, \"2.4\" \xC3\xA9");
    std::strcpy(w.pass, "correct horse battery");
    w.autoJoin = false;
    uint8_t blob[WifiSettings::kMaxBlob];
    size_t len = 0;
    check(w.encode(blob, sizeof blob, len) && len == 8 + std::strlen(w.ssid) + 21, "encoded");
    check(std::memcmp(blob, "WIFI\x01\x00", 6) == 0, "\"WIFI\", version 1, flags");
    WifiSettings back;
    check(WifiSettings::decode(blob, len, back) && std::strcmp(back.ssid, w.ssid) == 0 &&
              std::strcmp(back.pass, w.pass) == 0 && !back.autoJoin,
          "decoded: SSID with comma, quotes and UTF-8; passphrase; autoJoin");
    size_t l2 = 0;
    check(!w.encode(blob, len - 1, l2) && l2 == 0, "cap a byte short: refused");

    WifiSettings open;
    std::strcpy(open.ssid, "cafe");
    check(open.encode(blob, sizeof blob, len) && len == 12 && WifiSettings::decode(blob, len, back) && back.pass[0] == 0 &&
              back.autoJoin,
          "an open network (no passphrase)");

    WifiSettings hex;
    std::strcpy(hex.ssid, std::string(32, 'S').c_str());
    std::strcpy(hex.pass, std::string(64, 'a').c_str());
    hex.pass[10] = 'F';
    check(hex.encode(blob, sizeof blob, len) && len == WifiSettings::kMaxBlob && WifiSettings::decode(blob, len, back) &&
              std::strlen(back.ssid) == 32 && std::strlen(back.pass) == 64,
          "a 32 byte SSID and a 64 digit PSK: kMaxBlob");

    auto refused = [&](const char* ssid, const char* pass) {
        WifiSettings x;
        std::strncpy(x.ssid, ssid, sizeof x.ssid - 1);
        std::strncpy(x.pass, pass, sizeof x.pass - 1);
        size_t n = 0;
        return !x.valid() && !x.encode(blob, sizeof blob, n);
    };
    check(refused("", "password1"), "no SSID refused");
    check(refused("home", "short"), "a 7 character passphrase refused");
    check(refused("home", std::string(64, 'g').c_str()), "64 characters that aren't hex refused");
    check(refused("home", "tab\tinside"), "a control character in the passphrase refused");
    check(refused("home", "caf\xC3\xA9 is nice"), "non-ASCII in the passphrase refused");
    WifiSettings over;
    std::memset(over.ssid, 'x', sizeof over.ssid);   // no NUL
    check(!over.valid(), "an SSID without its NUL refused");

    // decode() refusals, each leaving `out` wiped.
    w.autoJoin = true;
    w.encode(blob, sizeof blob, len);
    std::vector<uint8_t> good(blob, blob + len);
    auto bad = [&](std::vector<uint8_t> v) {
        WifiSettings o;
        std::strcpy(o.pass, "leftover pass");
        return !WifiSettings::decode(v.data(), v.size(), o) && o.pass[0] == 0 && o.ssid[0] == 0;
    };
    std::vector<uint8_t> v;
    v = good; v[0] = 'w';                      check(bad(v), "magic wrong: refused, out wiped");
    v = good; v[4] = 2;                        check(bad(v), "version 2 refused");
    v = good; v[5] = 2;                        check(bad(v), "unknown flag refused");
    v = good; v.pop_back();                    check(bad(v), "a byte short refused");
    v = good; v.push_back(0);                  check(bad(v), "a byte too many refused");
    v = good; v[6] = 0;                        check(bad(v), "SSID length 0 refused");
    v = good; v[8] = 0;                        check(bad(v), "a NUL in the SSID refused");
    v = good; v[v.size() - 1] = 0x07;          check(bad(v), "a bad passphrase character refused");
    v = good; v.resize(9); v[6] = 1; v[7] = 0; v[8] = 'x'; check(!bad(v), "a one byte SSID, open: accepted");
    check(bad({}), "nothing refused");
    WifiSettings o;
    check(!WifiSettings::decode(nullptr, 10, o), "nullptr refused");

    // Through a LittleFsBlob.
    Rig r;
    r.start();
    LittleFsBlob b(r.fs, "/etc/wifi");
    WifiSettings s;
    std::strcpy(s.ssid, "home");
    std::strcpy(s.pass, "correct horse");
    s.encode(blob, sizeof blob, len);
    check(b.save(blob, len), "saved in /etc/wifi");
    std::memset(blob, 0, sizeof blob);
    WifiSettings got;
    check(b.load(blob, sizeof blob, len) == LittleFsBlob::Load::Ok && WifiSettings::decode(blob, len, got) &&
              std::strcmp(got.pass, "correct horse") == 0,
          "loaded and decoded");
    got.wipe();
    check(got.pass[0] == 0 && got.ssid[0] == 0, "wipe()");
}

static bool fakeRandom(uint8_t* out, size_t n, void*) {
    for (size_t i = 0; i < n; ++i) out[i] = static_cast<uint8_t>(i * 13 + 5);
    return true;
}

static void users() {
    std::printf("LittleFsUserStore\n");
    Rig r;
    r.start();
    LittleFsUserStore store(r.fs);
    auth::UserTable t;
    static uint8_t scratch[auth::UserTable::kMaxBlob];
    check(auth::loadUsers(t, store, scratch, sizeof scratch) == auth::iUserStore::Load::Missing && t.size() == 0,
          "a new device: Missing (first-admin setup allowed)");
    auth::User admin, op;
    check(auth::makeUser("admin", auth::Role::Admin, "correct horse", 1000, fakeRandom, nullptr, admin) &&
              auth::makeUser("op", auth::Role::Operator, "battery staple", 1000, fakeRandom, nullptr, op),
          "two users made");
    t.add(admin);
    t.add(op);
    check(auth::saveUsers(t, store, scratch, sizeof scratch), "saved");
    bool wiped = true;
    for (uint8_t x : scratch) wiped = wiped && x == 0;
    check(wiped, "scratch wiped after the save");
    check(r.exists("/etc/users"), "in /etc/users");
    check(r.restart(), "power cycled");
    auth::UserTable t2;
    check(auth::loadUsers(t2, store, scratch, sizeof scratch) == auth::iUserStore::Load::Ok && t2.size() == 2 &&
              std::strcmp(t2.at(0).name, "admin") == 0 && t2.at(1).role == auth::Role::Operator &&
              std::memcmp(t2.at(0).hash, admin.hash, sizeof admin.hash) == 0,
          "loaded back: both users, roles and hashes");

    // A file damaged so its CRC still passes can't happen by chance; one
    // that fails it is Failed, and the table is left empty.
    std::vector<uint8_t> f = r.rawRead("/etc/users");
    f[LittleFsBlob::kHeader + 20] ^= 0x10;
    r.raw("/etc/users", f);
    check(auth::loadUsers(t2, store, scratch, sizeof scratch) == auth::iUserStore::Load::Failed && t2.size() == 0,
          "damaged: Failed (no first-admin setup), the table empty");
    // A valid blob with a bad table inside (the CRC made to match): the
    // table's own check refuses it.
    std::vector<uint8_t> inner(f.begin() + LittleFsBlob::kHeader, f.end());
    const uint32_t crc = LittleFsBlob::crc32(inner.data(), inner.size());
    f[8] = static_cast<uint8_t>(crc); f[9] = static_cast<uint8_t>(crc >> 8);
    f[10] = static_cast<uint8_t>(crc >> 16); f[11] = static_cast<uint8_t>(crc >> 24);
    r.raw("/etc/users", f);
    check(auth::loadUsers(t2, store, scratch, sizeof scratch) == auth::iUserStore::Load::Failed && t2.size() == 0,
          "the CRC right but the table's check wrong: Failed");
    check(store.erase() && auth::loadUsers(t2, store, scratch, sizeof scratch) == auth::iUserStore::Load::Missing,
          "erase() (a factory reset): Missing again");
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    blob();
    powerCuts(false);
    powerCuts(true);
    wifi();
    users();
    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
