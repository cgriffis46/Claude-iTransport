// Host test for QspiNorFlash and LittleFsNor on it, against the simulated
// MX25R6435F and quad-SPI controller in test/sim/SimQspiNor.h: start-up
// (factory chip, QE and the L/H switch written once, protection cleared,
// locked status, asleep, busy, absent, other makers, sizes), reads,
// programs and erases (line modes, pages, busy polled by the controller,
// P_FAIL/E_FAIL), deep power-down, bus faults and timeouts, then LittleFS
// on it with a remount and a power cut at every point of a file update.
//
//   (L: a LittleFS v2.9 tree; cc -c -DLFS_NO_MALLOC -I$L $L/lfs.c $L/lfs_util.c)
//   (one line) g++ -std=c++14 -Wall -Wextra -DLFS_NO_MALLOC -Istorage/inc -Iinc -Itest/sim -I$L
//       storage/test/QspiNorFlash_test.cpp storage/src/QspiNorFlash.cpp storage/src/LittleFsNor.cpp lfs.o lfs_util.o
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "QspiNorFlash.h"
#include "LittleFsNor.h"
#include "SimQspiNor.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static uint64_t g_us = 0;
static uint32_t g_stepUs = 100;
static int g_yields = 0;
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_us / 1000); }
static void yieldFn(void*) { ++g_yields; g_us += g_stepUs; }

static QspiNorFlash::Config config() {
    QspiNorFlash::Config c;
    c.yield = yieldFn;
    c.now = clockFn;
    return c;
}

static const uint32_t kMx25r6435f = 0xC22817;
static const uint32_t kSize = 8u << 20;

struct Rig {
    SimQspiChip chip;
    SimQspiBus bus;
    QspiNorFlash flash;
    explicit Rig(uint32_t jedec = kMx25r6435f, uint32_t size = kSize, QspiNorFlash::Config c = config())
        : chip(jedec, size, g_us), bus(chip, g_us), flash(bus, c) {}
    bool clean() const { return chip.misuse == 0 && chip.tooFast == 0 && chip.early == 0 && bus.beginsWhileBusy == 0 && bus.badCommands == 0; }
};

static std::vector<uint8_t> pattern(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    std::mt19937 r(seed);
    for (auto& b : v) b = static_cast<uint8_t>(r());
    return v;
}

static void startUp() {
    std::printf("start-up\n");
    {
        Rig r;
        const bool ok = r.flash.begin();
        check(ok && r.flash.size() == kSize && r.flash.jedecId() == kMx25r6435f, "MX25R6435F: 8 MB");
        check(r.flash.quadMode() && r.flash.highPerformance() && r.bus.fast, "quad, high performance, the fast clock");
        check(r.chip.resets == 1 && r.chip.count[0x66] == 1, "reset enable and reset sent once");
        check((r.chip.srNv & 0x40) && (r.chip.cr2 & 0x02) && r.chip.statusWrites == 1 && r.flash.statusWrites() == 1,
              "a factory chip: QE and the L/H switch written in one status write");
        check(r.clean(), "nothing sent the chip refused, early, too fast or while busy");
        check(r.flash.begin() && r.chip.statusWrites == 1 && r.flash.statusWrites() == 1,
              "begin() again: the non-volatile bits are right, nothing written");
        r.chip.powerOn();
        r.bus.fast = false;
        g_us += 1000;
        check(r.flash.begin() && r.chip.statusWrites == 1 && r.bus.fast && r.clean(),
              "after a power cycle: nothing written, fast clock again");
    }
    {
        Rig r;
        r.chip.srNv = 0x3C;   // BP0..BP3
        r.chip.cr1 = 0x08;    // TB, kept
        check(r.flash.begin() && (r.chip.srNv & 0x3C) == 0 && (r.chip.srNv & 0x40) && r.chip.cr1 == 0x08 &&
                  r.chip.statusWrites == 1 && r.clean(),
              "block protection cleared with QE set, CR1 kept");
    }
    {
        Rig r;
        r.chip.srNv = 0x0C;
        r.chip.srLocked = true;
        check(!r.flash.begin() && r.flash.error() == QspiNorFlash::Error::WriteProtected && r.flash.size() == 0,
              "a locked status register: WriteProtected, no size");
        check(!r.flash.read(0, nullptr, 0) && r.flash.error() == QspiNorFlash::Error::NoChip,
              "read() after a failed begin(): NoChip");
    }
    {
        Rig r;
        r.chip.asleep = true;
        check(r.flash.begin() && r.chip.wakes == 1 && r.chip.asleepCommands == 0 && r.clean(),
              "left in deep power-down: woken by the NOP, nothing else lost");
    }
    {
        // An erase under way when the MCU reset: the chip reset ends it.
        Rig r;
        r.chip.srNv = 0x40;
        r.chip.cr2 = 0x02;
        r.chip.wel = true;
        r.chip.eraseUs = 200000;
        QspiCommand se; se.instruction = 0x20; se.addressLines = 1;
        r.chip.transact(se, nullptr, 0, true, 1000000);
        const bool b0 = r.chip.busy();
        const bool ok = r.flash.begin();
        check(b0 && ok && r.chip.resets == 1 && r.clean(),
              "an erase under way at start: the reset ends it, no command refused");
    }
    {
        Rig r;
        r.chip.absent = true;
        const uint64_t t0 = g_us;
        check(!r.flash.begin() && r.flash.error() == QspiNorFlash::Error::NoChip && g_us - t0 < 20000,
              "no chip: NoChip, quickly");
    }
    {
        Rig r(0xC22818, 16u << 20);   // MX25R12835F
        check(r.flash.begin() && r.flash.size() == (16u << 20), "MX25R12835F: 16 MB");
    }
    {
        Rig r(0xC22819, 32u << 20);
        check(!r.flash.begin() && r.flash.error() == QspiNorFlash::Error::TooBig, "32 MB: TooBig (4-byte addresses)");
    }
    {
        Rig r(0xEF4017, kSize);   // Winbond W25Q64: its QE is elsewhere
        const auto data = pattern(300, 1);
        std::vector<uint8_t> back(300);
        const bool ok = r.flash.begin() && r.flash.erase(0) && r.flash.program(100, data.data(), 300) &&
                        r.flash.read(100, back.data(), 300);
        check(ok && !r.flash.quadMode() && !r.flash.highPerformance() && !r.bus.fast && back == data,
              "W25Q64: one line (0Bh, 02h), slow clock, data right");
        check(r.chip.count[0xEB] == 0 && r.chip.count[0x38] == 0 && r.chip.count[0x0B] == 1 && r.chip.count[0x02] == 2 &&
                  r.chip.count[0x15] == 0 && r.chip.count[0x2B] == 0 && r.chip.statusWrites == 0 && r.clean(),
              "  no quad commands, no MX25R registers, no status write");
    }
    {
        QspiNorFlash::Config c = config();
        c.highPerformance = false;
        Rig r(kMx25r6435f, kSize, c);
        r.chip.cr2 = 0x02;
        check(r.flash.begin() && !(r.chip.cr2 & 0x02) && !r.bus.fast && r.flash.quadMode() && r.clean(),
              "highPerformance off: the L/H switch cleared (ultra low power), slow clock");
    }
    {
        // The fast clock on a chip in low-power mode reads garbage: what
        // begin() must not do. (Checks the simulator's rule.)
        Rig r;
        r.bus.fast = true;
        uint8_t sr = 0;
        QspiCommand rd; rd.instruction = 0x05; rd.dataLines = 1;
        r.chip.transact(rd, &sr, 1, false, r.bus.hz());
        check(r.chip.tooFast == 1 && sr == 0xFF, "the simulator: 40 MHz in low-power mode reads garbage");
        r.chip.tooFast = 0;
        check(r.flash.begin() && r.chip.tooFast == 0, "begin() starts on the slow clock");
    }
}

static void dataOps() {
    std::printf("reads, programs, erases\n");
    Rig r;
    check(r.flash.begin(), "begin()");
    const auto data = pattern(5000, 7);
    std::vector<uint8_t> back(5000);
    const int programsBefore = r.chip.programs;
    check(r.flash.erase(0x1000) && r.flash.erase(0x2000) && r.chip.erases == 2, "two sectors erased (20h)");
    check(r.flash.program(0x1000 + 77, data.data(), 5000) && r.chip.programs - programsBefore == 20,
          "5000 bytes from 77 bytes into a page: 20 page programs (38h)");
    check(r.flash.read(0x1000 + 77, back.data(), 5000) && back == data, "read back (EBh, 1-4-4)");
    check(std::memcmp(&r.chip.mem[0x1000 + 77], data.data(), 5000) == 0, "  the chip's cells hold it");
    check(r.chip.count[0x38] == 20 && r.chip.count[0xEB] == 2 && r.chip.count[0x2B] == 22,
          "  read in 4 KB pieces; the security register after each program and erase");
    check(r.clean() && r.bus.polls >= 22, "  the busy bit polled by the controller, nothing refused");
    check(r.flash.erase(0x1FFF) && r.chip.mem[0x1000] == 0xFF && r.chip.mem[0x1FFF] == 0xFF && r.chip.mem[0x2000] != 0xFF,
          "erase(0x1FFF): the sector holding it");
    uint8_t one = 0x5A;
    check(r.flash.program(kSize - 1, &one, 1) && r.chip.mem[kSize - 1] == 0x5A, "the last byte");
    check(!r.flash.program(kSize - 1, data.data(), 2) && r.flash.error() == QspiNorFlash::Error::Range,
          "past the end: Range");
    check(!r.flash.read(kSize, back.data(), 1) && !r.flash.erase(kSize), "read and erase past the end refused");

    // An erase takes 45 ms here: the CPU yields, the controller polls.
    const int y0 = g_yields;
    const uint64_t t0 = g_us;
    check(r.flash.erase(0x10000) && g_us - t0 >= 45000 && g_yields - y0 >= 400, "an erase: 45 ms of yields");

    r.chip.failProgram = true;
    check(!r.flash.program(0x3000, data.data(), 10) && r.flash.error() == QspiNorFlash::Error::ProgramFailed,
          "P_FAIL: ProgramFailed");
    r.chip.failProgram = false;
    r.chip.failErase = true;
    check(!r.flash.erase(0x3000) && r.flash.error() == QspiNorFlash::Error::EraseFailed, "E_FAIL: EraseFailed");
    r.chip.failErase = false;
    check(r.flash.erase(0x3000) && r.flash.program(0x3000, data.data(), 10), "the next ones clear the flags");

    r.chip.stuckBusy = true;
    const uint64_t t1 = g_us;
    const int aborts = r.bus.aborts;
    check(!r.flash.program(0x4000, data.data(), 10) && r.flash.error() == QspiNorFlash::Error::Timeout &&
              r.bus.aborts == aborts + 1 && g_us - t1 >= 399000 && g_us - t1 < 410000 && r.chip.misuse == 1,
          "stuck busy: the write enable ignored, waited for (eraseTimeoutMs): Timeout, the poll aborted");
    check(!r.bus.isBusy(), "  the bus free after");
    r.chip.stuckBusy = false;
    r.chip.misuse = 0;
    // Busy behind the driver's back (the first write enable ignored): waited for.
    r.chip.eraseUs = 30000;
    QspiCommand we; we.instruction = 0x06;
    QspiCommand se; se.instruction = 0x20; se.addressLines = 1; se.address = 0x6000;
    r.chip.transact(we, nullptr, 0, true, r.bus.hz());
    r.chip.transact(se, nullptr, 0, true, r.bus.hz());
    check(r.flash.program(0x4000, data.data(), 10) && r.chip.misuse == 1 && r.chip.mem[0x4000] == data[0],
          "busy when a program starts: its write enable ignored, the erase waited for, programmed");
    r.chip.misuse = 0;
    r.chip.srNv |= 0x0C;   // protected behind its back
    r.chip.srLocked = false;
    check(!r.flash.erase(0x4000) || r.chip.protectedHits == 1, "a protected chip ignores the erase");
    r.chip.srNv &= 0xC3;
    check(r.flash.begin() && r.flash.erase(0x4000) && r.chip.protectedHits == 1, "begin() unprotects it again");
}

static void busFaults() {
    std::printf("bus faults\n");
    Rig r;
    check(r.flash.begin(), "begin()");
    uint8_t b[16];
    r.bus.refuse = 5;
    check(r.flash.read(0, b, 16), "a bus refusing 5 starts: waited for, then read");
    r.bus.refuse = 1000000;
    const uint64_t t0 = g_us;
    check(!r.flash.read(0, b, 16) && r.flash.error() == QspiNorFlash::Error::Bus && g_us - t0 >= 199000 &&
              g_us - t0 < 210000,
          "a bus that never starts: Bus after busTimeoutMs");
    r.bus.refuse = 0;
    r.bus.failNext = true;
    check(!r.flash.read(0, b, 16) && r.flash.error() == QspiNorFlash::Error::Bus, "a transfer that fails: Bus");
    r.bus.hang = true;
    const int aborts = r.bus.aborts;
    check(!r.flash.read(0, b, 16) && r.flash.error() == QspiNorFlash::Error::Bus && r.bus.aborts == aborts + 1,
          "a transfer that never ends: Bus, aborted");
    r.bus.hang = false;
    check(r.flash.read(0, b, 16), "then it works again");
}

static void powerDown() {
    std::printf("deep power-down\n");
    Rig r;
    check(!r.flash.powerDown() && r.flash.error() == QspiNorFlash::Error::NoChip, "powerDown() before begin(): NoChip");
    check(r.flash.begin(), "begin()");
    check(r.flash.powerDown() && r.flash.asleep() && r.chip.asleep && r.chip.powerDowns == 1, "B9h");
    check(r.flash.powerDown() && r.chip.powerDowns == 1, "a second powerDown() sends nothing");
    uint8_t b[4];
    const uint64_t t0 = g_us;
    check(r.flash.read(0, b, 4) && !r.flash.asleep() && r.chip.wakes == 1 && r.chip.asleepCommands == 0 &&
              g_us - t0 >= 1000 && r.clean(),
          "the next read: a NOP, at least 1 ms, then the read");
    check(r.flash.powerDown() && r.flash.erase(0) && r.chip.wakes == 2 && r.clean(), "an erase wakes it too");
    // Busy when asked to sleep: the erase finishes first.
    r.chip.eraseUs = 300000;
    QspiCommand we; we.instruction = 0x06;
    r.chip.transact(we, nullptr, 0, true, r.bus.hz());
    QspiCommand se; se.instruction = 0x20; se.addressLines = 1; se.address = 0x5000;
    r.chip.transact(se, nullptr, 0, true, r.bus.hz());
    check(r.chip.busy() && r.flash.powerDown() && r.chip.asleep && r.clean(), "busy: B9h once the erase is done");

    QspiNorFlash::Config c = config();
    c.now = nullptr;
    Rig n(kMx25r6435f, kSize, c);
    n.chip.asleep = true;
    g_stepUs = 1000;   // without a clock a timeout counts looks: here 1 ms each
    check(n.flash.begin() && n.flash.powerDown() && n.flash.erase(0) && n.clean() && n.chip.wakes == 2,
          "no clock: begin, sleep, wake");
    g_stepUs = 100;
}

// LittleFS on it, with a power cut at each program or erase of an update.
// LFS_NO_MALLOC: each open file brings its own cache.
static uint8_t g_fileBuf[LittleFsNor::kCacheBytes];
static int openFile(LittleFsNor& fs, lfs_file_t* f, const char* name, int flags) {
    static struct lfs_file_config fc;
    std::memset(&fc, 0, sizeof fc);
    fc.buffer = g_fileBuf;
    return lfs_file_opencfg(fs.lfs(), f, name, flags, &fc);
}
static bool writeFile(LittleFsNor& fs, const char* name, const std::string& text) {
    lfs_file_t f;
    if (openFile(fs, &f, name, LFS_O_WRONLY | LFS_O_CREAT | LFS_O_TRUNC) < 0) return false;
    const bool ok = lfs_file_write(fs.lfs(), &f, text.data(), text.size()) == static_cast<lfs_ssize_t>(text.size());
    return lfs_file_close(fs.lfs(), &f) >= 0 && ok;
}
static std::string readFile(LittleFsNor& fs, const char* name) {
    lfs_file_t f;
    if (openFile(fs, &f, name, LFS_O_RDONLY) < 0) return "<none>";
    char buf[8192];
    const lfs_ssize_t n = lfs_file_read(fs.lfs(), &f, buf, sizeof buf);
    lfs_file_close(fs.lfs(), &f);
    return n < 0 ? "<error>" : std::string(buf, static_cast<size_t>(n));
}

static void littleFs() {
    std::printf("LittleFS\n");
    std::string v1(3000, 'a'), v2(5000, 'b');
    for (size_t i = 0; i < v1.size(); ++i) v1[i] = static_cast<char>('a' + i % 26);
    for (size_t i = 0; i < v2.size(); ++i) v2[i] = static_cast<char>('A' + i % 26);
    {
        Rig r;
        LittleFsNor::Config fc;
        fc.firstSector = 16;   // the first 64 KB left for something else
        LittleFsNor fs(r.flash, fc);
        check(r.flash.begin() && fs.mount() && fs.blockCount() == 2048 - 16, "formatted and mounted: 2032 blocks");
        check(writeFile(fs, "boot_count", "1") && writeFile(fs, "index.html", v1), "two files written");
        fs.unmount();
        for (uint32_t i = 0; i < 16 * 4096; ++i) {
            if (r.chip.mem[i] != 0xFF) { check(false, "nothing below firstSector"); break; }
        }
        LittleFsNor fs2(r.flash, fc);
        check(fs2.mount() && readFile(fs2, "boot_count") == "1" && readFile(fs2, "index.html") == v1,
              "remounted: both files as written");
        check(r.clean(), "  nothing refused by the chip");
    }
    int old = 0, fresh = 0, bad = 0;
    long k = 0;
    for (;; ++k) {
        Rig r;
        LittleFsNor::Config fc;
        LittleFsNor fs(r.flash, fc);
        if (!r.flash.begin() || !fs.mount() || !writeFile(fs, "index.html", v1)) { ++bad; break; }
        r.chip.cutAfter = k;
        writeFile(fs, "index.html", v2);
        const bool cut = r.chip.dead;
        fs.unmount();
        r.chip.powerOn();
        g_us += 1000;
        LittleFsNor again(r.flash, fc);
        const bool ok = r.flash.begin() && again.mount();
        const std::string got = ok ? readFile(again, "index.html") : "<unmountable>";
        if (got == v1) ++old;
        else if (got == v2) ++fresh;
        else ++bad;
        if (!cut) break;
    }
    char what[160];
    std::snprintf(what, sizeof what, "a power cut at each of %ld points of an update: old file %d times, new %d, never corrupt",
                  k, old, fresh);
    check(bad == 0 && old > 0 && fresh > 0, what);
}

int main() {
    startUp();
    dataOps();
    busFaults();
    powerDown();
    littleFs();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
