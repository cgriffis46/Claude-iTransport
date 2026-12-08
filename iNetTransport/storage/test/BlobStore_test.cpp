// Host test for the iBlobStore implementations and the SPI FRAM driver:
//  - SpiFram on SimSpiFram: every device ID in its table (size, address
//    width), Cypress's continuation codes, an unknown ID, Config::sizeBytes,
//    no chip, block protection cleared, WPEN with WP low refused, data both
//    ways at 2- and 3-byte addresses, ranges, a bus that refuses, fails or
//    never finishes (timeouts), and a chip that vanishes (WEL never set);
//  - NvRamBlobStore on it: Missing, Ok, alternating slots, the sequence
//    number wrapping, a blob longer than cap, an empty blob, erase, a slot
//    decayed (the other used, fellBack()), both bad (Failed), and a power
//    cut after every byte of a save (the old blob or the new, never a mix);
//  - LittleFsBlob as an iBlobStore on LittleFS on the simulated MX25R6435F
//    (LittleFsBlob_test has its own file-level checks): Missing, Ok,
//    replacing, folders made, a leftover .new, cap, erase, bad paths, a power
//    cut at every program and erase of a save (old or new, always mountable),
//    and the erases a save costs (for the wear estimate).
//
//   (one line) g++ -std=c++14 -Wall -Wextra -DLFS_NO_MALLOC -Istorage/inc -Iinc -Itest/sim
//       -I../iTransport/itransport/inc -I$L storage/test/BlobStore_test.cpp storage/src/SpiFram.cpp
//       storage/src/NvRamBlobStore.cpp storage/src/LittleFsBlob.cpp storage/src/LittleFsNor.cpp
//       storage/src/QspiNorFlash.cpp lfs.o lfs_util.o
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "LittleFsBlob.h"
#include "LittleFsNor.h"
#include "NvRamBlobStore.h"
#include "QspiNorFlash.h"
#include "SimQspiNor.h"
#include "SimSpiFram.h"
#include "SpiFram.h"

static int g_failures = 0, g_checks = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

typedef std::vector<uint8_t> Bytes;
static Bytes pattern(size_t n, uint8_t seed) {
    Bytes b(n);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<uint8_t>(seed + i * 7 + (i >> 8));
    return b;
}

static uint64_t g_us = 0;
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
static void yieldFn(void*) { g_us += 100; }

static SpiFram::Config framConfig() {
    SpiFram::Config c;
    c.yield = yieldFn;
    c.now = clockFn;
    return c;
}

static const uint8_t kMb85rs64v[9] = {0x04, 0x7F, 0x03, 0x02, 0, 0, 0, 0, 0};
static const uint8_t kMb85rs1mt[9] = {0x04, 0x7F, 0x27, 0x03, 0, 0, 0, 0, 0};
static const uint8_t kFm25v02[9] = {0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0x7F, 0xC2, 0x22, 0x00};
static const uint8_t kMr45v064b[9] = {0xAE, 0x83, 0x05, 0, 0, 0, 0, 0, 0};
static const uint8_t kUnknown[9] = {0x04, 0x7F, 0x99, 0x99, 0, 0, 0, 0, 0};

// ---------------------------------------------------------------- SpiFram

static void framIds() {
    std::printf("SpiFram: device IDs\n");
    struct Case { const uint8_t* id; uint32_t size; uint8_t ab; const char* name; };
    const Case cases[] = {
        {kMb85rs64v, 8192, 2, "MB85RS64V: 8 KB, 2-byte addresses"},
        {kMb85rs1mt, 131072, 3, "MB85RS1MT: 128 KB, 3-byte addresses"},
        {kFm25v02, 32768, 2, "FM25V02 (six continuation codes, C2 22 00): 32 KB"},
        {kMr45v064b, 8192, 2, "MR45V064B (no continuation code): 8 KB"},
    };
    for (const Case& c : cases) {
        uint8_t id[9];
        std::memcpy(id, c.id, 9);
        SimSpiFram chip(c.size, *reinterpret_cast<const uint8_t(*)[9]>(id));
        SpiFram f(chip, framConfig());
        check(f.begin() && f.size() == c.size && f.addressBytes() == c.ab, c.name);
    }
    {
        SimSpiFram chip(8192, kUnknown);
        SpiFram f(chip, framConfig());
        check(!f.begin() && f.error() == SpiFram::Error::UnknownChip && f.size() == 0, "an unknown ID: UnknownChip");
        SpiFram::Config c = framConfig();
        c.sizeBytes = 8192;
        SpiFram g(chip, c);
        check(g.begin() && g.size() == 8192, "...or Config::sizeBytes, trusted");
    }
    {
        SimSpiFram chip(8192, kMb85rs64v);
        chip.absent = true;
        SpiFram f(chip, framConfig());
        check(!f.begin() && f.error() == SpiFram::Error::NoChip, "nothing on the bus (0xFF): NoChip");
        uint8_t zeros[9] = {};
        SimSpiFram z(8192, zeros);
        SpiFram g(z, framConfig());
        check(!g.begin() && g.error() == SpiFram::Error::NoChip, "all zeros: NoChip");
    }
    for (int k = 0; k < 9; ++k) {   // each byte's role
        uint8_t id[9];
        std::memcpy(id, kFm25v02, 9);
        id[k] ^= 0x01;
        if (SpiFram::sizeFromId(id) != 0) { check(false, "a changed FM25V02 ID byte still known"); break; }
    }
}

static void framData() {
    std::printf("SpiFram: data, protection, faults\n");
    {
        SimSpiFram chip(8192, kMb85rs64v);
        chip.sr = 0x0C;   // BP1 BP0: all protected
        SpiFram f(chip, framConfig());
        check(f.begin() && chip.sr == 0 && chip.statusWrites == 1, "block protection cleared at begin()");
        const Bytes d = pattern(300, 1);
        Bytes back(300);
        check(f.write(8192 - 300, d.data(), d.size()) && f.read(8192 - 300, back.data(), back.size()) && back == d,
              "300 bytes at the end, read back");
        check(chip.writesWithoutWel == 0 && !chip.wel, "every write had WEL; the chip cleared it after");
        check(!f.write(8192 - 299, d.data(), d.size()) && f.error() == SpiFram::Error::Range, "past the end: Range");
        check(!f.read(8192, back.data(), 1) && f.error() == SpiFram::Error::Range, "a read past the end: Range");
        check(f.read(0, nullptr, 0) && f.write(8191, d.data(), 1), "zero bytes, the last byte");
    }
    {
        SimSpiFram chip(8192, kMb85rs64v);
        chip.sr = 0x84;   // WPEN, BP0
        chip.wpPinLow = true;
        SpiFram f(chip, framConfig());
        check(!f.begin() && f.error() == SpiFram::Error::WriteProtected && f.size() == 0,
              "WPEN with WP held low: WriteProtected, unusable");
    }
    {
        SimSpiFram chip(256 * 1024, kMb85rs1mt);   // the sim's size picks 3-byte addresses
        uint8_t id[9];
        std::memcpy(id, kMb85rs1mt, 9);
        SpiFram f(chip, framConfig());
        check(f.begin(), "128 KB part on a 256 KB array (begin)");
        const Bytes d = pattern(1000, 9);
        Bytes back(1000);
        check(f.write(70000, d.data(), d.size()) && f.read(70000, back.data(), back.size()) && back == d &&
                  chip.mem[70000] == d[0],
              "above 64 KB: 3-byte addresses land where meant");
    }
    {
        SimSpiFram chip(8192, kMb85rs64v);
        SpiFram f(chip, framConfig());
        f.begin();
        chip.refuse = 3;
        chip.busyPolls = 5;
        uint8_t b = 0x5A, r = 0;
        check(f.write(10, &b, 1) && f.read(10, &r, 1) && r == 0x5A, "a bus refusing a while, slow to finish: waits");
        chip.refuse = 1000000;
        const uint64_t t0 = g_us;
        check(!f.write(10, &b, 1) && f.error() == SpiFram::Error::Bus && g_us - t0 >= 199000 && g_us - t0 < 400000,
              "a bus refusing for ever: Bus after busTimeoutMs (200 ms)");
        chip.refuse = 0;
        chip.busyPolls = 1000000;
        check(!f.read(10, &r, 1) && f.error() == SpiFram::Error::Bus, "a transfer never finishing: Bus");
        chip.busyPolls = 0;
        chip.failNext = 1;
        check(!f.read(10, &r, 1) && f.error() == SpiFram::Error::Bus, "a failed transfer: Bus");
        chip.absent = true;
        check(!f.write(10, &b, 1) && f.error() == SpiFram::Error::WriteProtected, "the chip gone: WEL never set, refused");
    }
}

// ---------------------------------------------------------------- NvRamBlobStore

struct FramRig {
    SimSpiFram chip{8192, kMb85rs64v};
    SpiFram    fram{chip, framConfig()};
    NvRamBlobStore store{fram, cfg()};
    static NvRamBlobStore::Config cfg() {
        NvRamBlobStore::Config c;
        c.base = 256;
        c.slotBytes = 1024;
        return c;
    }
    FramRig() { fram.begin(); }
    Bytes load(iBlobStore::Load& r, size_t cap = 2048) {
        Bytes b(cap);
        size_t len = 0;
        r = store.load(b.data(), b.size(), len);
        b.resize(len);
        return b;
    }
};

static void nvRam() {
    std::printf("NvRamBlobStore on SpiFram\n");
    FramRig r;
    iBlobStore::Load res;
    r.load(res);
    check(res == iBlobStore::Load::Missing, "a new (zeroed) chip: Missing");
    const Bytes a = pattern(500, 1), b = pattern(700, 2), c = pattern(1008, 3);
    check(r.store.save(a.data(), a.size()) && r.load(res) == a && res == iBlobStore::Load::Ok, "saved, loaded");
    const uint32_t s1 = r.store.sequence();
    check(r.store.save(b.data(), b.size()) && r.load(res) == b && r.store.sequence() == s1 + 1, "the next save: newer");
    check(std::memcmp(&r.chip.mem[256 + 16], a.data(), a.size()) == 0 &&
              std::memcmp(&r.chip.mem[256 + 1024 + 16], b.data(), b.size()) == 0,
          "in alternate slots (A keeps the one before)");
    check(r.store.save(c.data(), c.size()) && r.load(res) == c, "a blob filling a slot (1008 bytes)");
    check(!r.store.save(c.data(), 1009), "one byte more: refused");
    check(r.load(res) == c, "...and nothing changed");
    Bytes small(100);
    size_t len = 0;
    check(r.store.load(small.data(), small.size(), len) == iBlobStore::Load::Failed && len == 0,
          "longer than cap: Failed");
    check(r.store.save(nullptr, 0) && r.load(res).empty() && res == iBlobStore::Load::Ok, "an empty blob");
    check(r.store.erase() && (r.load(res), res == iBlobStore::Load::Missing), "erase(): Missing");
    // Nothing outside the slots was written.
    bool outside = false;
    for (size_t i = 0; i < 256; ++i) outside = outside || r.chip.mem[i] != 0;
    for (size_t i = 256 + 2048; i < r.chip.mem.size(); ++i) outside = outside || r.chip.mem[i] != 0;
    check(!outside, "nothing written outside the two slots");

    // Decay in the newest slot: the older one, and fellBack().
    r.store.save(a.data(), a.size());
    r.store.save(b.data(), b.size());   // B newest
    r.chip.mem[256 + 1024 + 16 + 100] ^= 0x10;
    Bytes got = r.load(res);
    check(res == iBlobStore::Load::Ok && got == a && r.store.fellBack(), "the newest slot decayed: the older, fellBack()");
    check(r.store.save(c.data(), c.size()) && r.load(res) == c && !r.store.fellBack(),
          "the next save goes over the bad slot");
    r.chip.mem[256 + 16 + 5] ^= 0x01;
    r.chip.mem[256 + 1024 + 16 + 5] ^= 0x01;
    r.load(res);
    check(res == iBlobStore::Load::Failed, "both slots bad: Failed, not Missing");
    r.chip.mem[256 + 1024 + 10] = 0xFF;   // a length past the slot (with the magic)
    r.load(res);
    check(res == iBlobStore::Load::Failed, "a length past the slot: Failed");

    // The sequence number wrapping.
    {
        FramRig w;
        w.store.save(a.data(), a.size());   // slot A, seq 1
        // Make slot A's number 0xFFFFFFFF, CRC and all.
        uint8_t h[16];
        std::memcpy(h, &w.chip.mem[256], 16);
        const uint32_t seq = 0xFFFFFFFFu;
        for (int i = 0; i < 4; ++i) h[4 + i] = static_cast<uint8_t>(seq >> (8 * i));
        uint32_t crc = NvRamBlobStore::crc32c(a.data(), a.size(), NvRamBlobStore::crc32c(h + 4, 8));
        for (int i = 0; i < 4; ++i) h[12 + i] = static_cast<uint8_t>(crc >> (8 * i));
        std::memcpy(&w.chip.mem[256], h, 16);
        NvRamBlobStore fresh(w.fram, FramRig::cfg());
        Bytes buf(2048);
        size_t n = 0;
        check(fresh.load(buf.data(), buf.size(), n) == iBlobStore::Load::Ok && fresh.sequence() == seq, "number 0xFFFFFFFF");
        check(fresh.save(b.data(), b.size()) && fresh.sequence() == 0, "the next is 0, in slot B");
        NvRamBlobStore again(w.fram, FramRig::cfg());
        check(again.load(buf.data(), buf.size(), n) == iBlobStore::Load::Ok && n == b.size() &&
                  std::memcmp(buf.data(), b.data(), n) == 0,
              "0 is newer than 0xFFFFFFFF");
    }

    // The check value: CRC-32C's published check, and blind spots of CRC-32.
    {
        const uint8_t s9[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
        check(NvRamBlobStore::crc32c(s9, 9) == 0xE3069283u, "CRC-32C of \"123456789\" is 0xE3069283");
        // Two blobs of the same length, each ending with its own CRC-32 (as
        // PlcRetainCodec's do). Save X, then put Y's bytes under X's header:
        // the header must no longer pass.
        auto sealed = [](uint8_t seed) {
            Bytes b = pattern(200, seed);
            uint32_t c = 0xFFFFFFFFu;   // zlib CRC-32 of the first 196 bytes
            for (size_t i = 0; i < 196; ++i) {
                c ^= b[i];
                for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
            c = ~c;
            for (int k = 0; k < 4; ++k) b[196 + k] = static_cast<uint8_t>(c >> (8 * k));
            return b;
        };
        const Bytes x = sealed(1), y = sealed(2);
        FramRig g;
        check(g.store.save(x.data(), x.size()), "a self-checked blob saved (slot A)");
        std::memcpy(&g.chip.mem[256 + 16], y.data(), y.size());   // another one under A's header
        g.load(res);
        check(res == iBlobStore::Load::Failed, "another self-checked blob of the same length under its header: Failed");
    }

    // A chip full of noise: no magic, Missing (and saving works).
    {
        FramRig g;
        std::mt19937 rng(7);
        for (auto& x : g.chip.mem) x = static_cast<uint8_t>(rng());
        g.load(res);
        check(res == iBlobStore::Load::Missing, "noise without the magic: Missing");
        check(g.store.save(a.data(), a.size()) && g.load(res) == a, "...and the first save loads back");
    }

    // A store that doesn't fit the chip.
    {
        FramRig g;
        NvRamBlobStore::Config c;
        c.base = 8192 - 1000;
        c.slotBytes = 1024;
        NvRamBlobStore big(g.fram, c);
        Bytes buf(16);
        size_t n = 0;
        check(!big.save(a.data(), 10) && big.load(buf.data(), buf.size(), n) == iBlobStore::Load::Failed,
              "slots past the chip's end: refused");
    }
}

static void nvRamPowerCuts() {
    std::printf("NvRamBlobStore: a power cut after every byte of a save\n");
    const Bytes first = pattern(300, 11), second = pattern(420, 99);
    int old = 0, fresh = 0, bad = 0;
    long k = 0;
    for (;; ++k) {
        FramRig r;
        r.store.save(first.data(), first.size());
        r.store.save(second.data(), second.size());   // both slots in use
        const Bytes third = pattern(300 + static_cast<size_t>(k % 7), static_cast<uint8_t>(k));
        r.chip.cutAfter = k;
        r.store.save(third.data(), third.size());
        const bool cut = r.chip.dead;
        r.chip.powerOn();
        NvRamBlobStore after(r.fram, FramRig::cfg());   // a fresh boot
        Bytes buf(2048);
        size_t n = 0;
        const iBlobStore::Load res = after.load(buf.data(), buf.size(), n);
        buf.resize(n);
        if (res == iBlobStore::Load::Ok && buf == second) ++old;
        else if (res == iBlobStore::Load::Ok && buf == third) ++fresh;
        else ++bad;
        if (!cut) break;
    }
    char what[200];
    std::snprintf(what, sizeof what, "%ld cut points: the old blob %d times, the new %d, never anything else", k, old, fresh);
    check(bad == 0 && old > 300 && fresh >= 1, what);

    // The very first save cut: Missing or Failed, never a blob.
    int missing = 0, failed = 0, other = 0;
    for (long c = 0;; ++c) {
        FramRig r;
        r.chip.cutAfter = c;
        r.store.save(first.data(), first.size());
        const bool cut = r.chip.dead;
        r.chip.powerOn();
        NvRamBlobStore after(r.fram, FramRig::cfg());
        Bytes buf(2048);
        size_t n = 0;
        const iBlobStore::Load res = after.load(buf.data(), buf.size(), n);
        if (!cut) break;
        if (res == iBlobStore::Load::Missing) ++missing;
        else if (res == iBlobStore::Load::Failed) ++failed;
        else ++other;
    }
    std::snprintf(what, sizeof what, "the first save cut: Missing %d times, Failed %d, a blob never", missing, failed);
    check(other == 0 && missing > 0 && failed > 0, what);
}

// ---------------------------------------------------------------- LittleFsBlob

struct NoLock : iLock {
    int depth = 0;
    void lock() override { ++depth; }
    void unlock() override { --depth; }
};

struct LfsRig {
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash;
    NoLock lock;
    LittleFsNor fs;
    static QspiNorFlash::Config qc() {
        QspiNorFlash::Config c;
        c.yield = yieldFn;
        c.now = clockFn;
        return c;
    }
    static LittleFsNor::Config lc(iLock* l, uint32_t sectors) {
        LittleFsNor::Config c;
        c.lock = l;
        c.sectors = sectors;
        return c;
    }
    explicit LfsRig(uint32_t sectors = 64) : flash(bus, qc()), fs(flash, lc(&lock, sectors)) {}
    bool start() { return flash.begin() && fs.mount(); }
};

static Bytes loadAll(iBlobStore& s, iBlobStore::Load& r, size_t cap = 4096) {
    Bytes b(cap);
    size_t len = 0;
    r = s.load(b.data(), b.size(), len);
    b.resize(len);
    return b;
}

static void littleFs() {
    std::printf("LittleFsBlob as an iBlobStore on the simulated MX25R6435F\n");
    LfsRig r;
    check(r.start(), "mounted");
    LittleFsBlob blob(r.fs, "/plc/retain.bin");
    iBlobStore& s = blob;   // through the interface, as PlcRetainSaver uses it
    iBlobStore::Load res;
    loadAll(s, res);
    check(res == iBlobStore::Load::Missing, "nothing yet: Missing");
    const Bytes a = pattern(300, 1), b = pattern(2000, 2);
    check(s.save(a.data(), a.size()) && loadAll(s, res) == a && res == iBlobStore::Load::Ok, "saved (folder made), loaded");
    check(s.save(b.data(), b.size()) && loadAll(s, res) == b, "replaced by a bigger one (beyond inline size)");
    check(s.save(a.data(), a.size()) && loadAll(s, res) == a, "and back");
    struct lfs_info info;
    check(lfs_stat(r.fs.lfs(), "/plc/retain.bin.new", &info) == LFS_ERR_NOENT, "no .new left behind");
    Bytes small(10);
    size_t len = 0;
    check(s.load(small.data(), small.size(), len) == iBlobStore::Load::Failed && len == 0, "longer than cap: Failed");
    check(r.lock.depth == 0, "the lock released every time");

    // A leftover .new (a cut save) is harmless.
    {
        lfs_file_t f;
        uint8_t buf[LittleFsNor::kCacheBytes];
        struct lfs_file_config fc = {};
        fc.buffer = buf;
        lfs_file_opencfg(r.fs.lfs(), &f, "/plc/retain.bin.new", LFS_O_WRONLY | LFS_O_CREAT, &fc);
        lfs_file_write(r.fs.lfs(), &f, "junk", 4);
        lfs_file_close(r.fs.lfs(), &f);
    }
    check(loadAll(s, res) == a, "a leftover .new: the file still loads");
    check(s.save(b.data(), b.size()) && loadAll(s, res) == b, "and the next save goes through it");
    check(s.erase() && (loadAll(s, res), res == iBlobStore::Load::Missing), "erase(): Missing");
    check(s.erase(), "erase() again: fine");
    check(s.save(nullptr, 0) && (loadAll(s, res).empty() && res == iBlobStore::Load::Ok), "an empty blob");

    LittleFsBlob noSlash(r.fs, "retain.bin"), dir(r.fs, "/plc/"),
        longer(r.fs, std::string(LittleFsBlob::kMaxPath, 'x').insert(0, "/").c_str());
    check(!noSlash.save(a.data(), 1) && noSlash.load(small.data(), small.size(), len) == iBlobStore::Load::Failed &&
              !dir.save(a.data(), 1) && dir.load(small.data(), small.size(), len) == iBlobStore::Load::Failed &&
              !longer.save(a.data(), 1) && longer.load(small.data(), small.size(), len) == iBlobStore::Load::Failed,
          "bad paths (relative, a folder, too long): refused, Failed");
    check(loadAll(s, res).empty() && res == iBlobStore::Load::Ok, "and the good file untouched by them");
    LittleFsBlob deep(r.fs, "/a/b/c.bin");
    check(deep.save(a.data(), a.size()) && loadAll(deep, res) == a, "folders two deep");

    LittleFsBlob isDir(r.fs, "/a/b");   // a folder where the file should be
    check(isDir.load(small.data(), small.size(), len) == iBlobStore::Load::Failed,
          "the path is a folder: Failed (not Missing)");

    r.fs.unmount();
    check(!s.save(a.data(), a.size()) && s.load(small.data(), small.size(), len) == iBlobStore::Load::Failed,
          "unmounted: refused, Failed");
}

static void littleFsPowerCuts() {
    std::printf("LittleFsBlob: a power cut at every program and erase of a save\n");
    const Bytes first = pattern(400, 5), second = pattern(400, 6);
    int old = 0, fresh = 0, bad = 0, unmountable = 0;
    long k = 0;
    for (;; ++k) {
        LfsRig r(64);
        if (!r.start()) { ++bad; break; }
        LittleFsBlob s(r.fs, "/plc/retain.bin");
        // Some history first, so the save lands on a used metadata block.
        for (int i = 0; i < 20; ++i) {
            const Bytes x = pattern(400, static_cast<uint8_t>(100 + i));
            s.save(x.data(), x.size());
        }
        s.save(first.data(), first.size());
        r.chip.cutAfter = k;
        s.save(second.data(), second.size());
        const bool cut = r.chip.dead;
        r.fs.unmount();
        r.chip.powerOn();
        g_us += 1000;
        const bool ok = r.flash.begin() && r.fs.mount();
        if (!ok) ++unmountable;
        LittleFsBlob after(r.fs, "/plc/retain.bin");
        iBlobStore::Load res = iBlobStore::Load::Failed;
        const Bytes got = ok ? loadAll(after, res) : Bytes();
        if (ok && res == iBlobStore::Load::Ok && got == first) ++old;
        else if (ok && res == iBlobStore::Load::Ok && got == second) ++fresh;
        else ++bad;
        // ...and it saves again afterwards.
        if (ok && !(after.save(second.data(), second.size()) && loadAll(after, res) == second)) ++bad;
        if (!cut) break;
    }
    char what[200];
    std::snprintf(what, sizeof what, "%ld cut points: old %d, new %d, never partial, always mountable", k, old, fresh);
    check(bad == 0 && unmountable == 0 && old > 0 && fresh > 0 && k >= 2, what);
}

// Counts erases per 4 KB sector between LittleFS and the flash.
struct CountingFlash : iNorFlash {
    iNorFlash& f;
    std::vector<uint32_t> perSector;
    explicit CountingFlash(iNorFlash& f) : f(f) {}
    uint32_t size() const override { return f.size(); }
    bool read(uint32_t a, void* b, size_t n) override { return f.read(a, b, n); }
    bool program(uint32_t a, const void* d, size_t n) override { return f.program(a, d, n); }
    bool erase(uint32_t a) override {
        if (perSector.empty()) perSector.assign(f.size() / kSectorBytes, 0);
        ++perSector[a / kSectorBytes];
        return f.erase(a);
    }
    bool powerDown() override { return f.powerDown(); }
};

static void littleFsWear() {
    std::printf("LittleFsBlob: wear\n");
    SimQspiChip chip{0xC22817, 8u << 20, g_us};
    SimQspiBus bus{chip, g_us};
    QspiNorFlash flash(bus, LfsRig::qc());
    CountingFlash counting(flash);
    NoLock lock;
    LittleFsNor fs(counting, LfsRig::lc(&lock, 0));   // the whole 8 MB chip, as the bring-up mounts it
    check(flash.begin() && fs.mount(), "mounted (8 MB)");
    LittleFsBlob s(fs, "/plc/retain.bin");
    // 200 bytes (212 with LittleFsBlob's header) fits LittleFS's inline
    // limit (256: the cache), so the blob lives in its folder's metadata;
    // 600 bytes needs a block of its own every save.
    for (size_t bytes : {size_t(200), size_t(600)}) {
        const int kSaves = bytes <= 256 ? 12000 : 3000;   // enough for the metadata pair to move
        counting.perSector.assign(flash.size() / iNorFlash::kSectorBytes, 0);
        const uint32_t e0 = fs.erases(), p0 = fs.programs();
        bool ok = true;
        for (int i = 0; i < kSaves && ok; ++i) {
            Bytes x = pattern(bytes, static_cast<uint8_t>(i));
            ok = s.save(x.data(), x.size());
        }
        const uint32_t e = fs.erases() - e0, p = fs.programs() - p0;
        uint32_t most = 0, touched = 0;
        for (uint32_t n : counting.perSector) {
            if (n > most) most = n;
            if (n) ++touched;
        }
        char what[260];
        std::snprintf(what, sizeof what, "%d saves of %zu bytes: %u erases (%.3f a save) over %u sectors, the most "
                      "erased %u times; %.1f page programs a save",
                      kSaves, bytes, e, double(e) / kSaves, touched, most, double(p) / kSaves);
        check(ok && e > 0, what);
        if (bytes <= 256) check(touched > 2, "inline: the metadata pair moved (block_cycles 500), not two sectors for ever");
        // Years until the chip's 2048 sectors have each had 100k erases, if
        // LittleFS's allocator and its metadata relocation (every 500
        // erases) spread them evenly: an upper bound, not a promise.
        const double perSave = double(e) / kSaves;
        for (int every : {1, 10}) {
            const double perDay = perSave * 86400.0 / every;
            std::printf("    a save every %2d s: %.0f erases a day; evenly spread, 100k cycles a sector in %.0f years\n",
                        every, perDay, 2048.0 * 100000.0 / perDay / 365.0);
        }
    }
}

int main() {
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    framIds();
    framData();
    nvRam();
    nvRamPowerCuts();
    littleFs();
    littleFsPowerCuts();
    littleFsWear();
    std::printf("%s (%d checks, %d failures)\n", g_failures ? "FAILED" : "passed", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
