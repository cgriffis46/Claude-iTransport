// Host test for Stm32QspiBus: QspiNorFlash and LittleFsNor over it, on ST's
// real stm32l4xx_hal_qspi.c (STM32L4_HAL_DIR, compiled as C++ for the PC),
// over a simulated QUADSPI peripheral (test/stm32/SimQuadSpi.h) with the
// simulated MX25R6435F (test/sim/SimQspiNor.h) on its lines. The handle is
// set up as ST's BSP for the B-L475E-IOT01A sets it; the HAL's interrupt
// handler is run whenever the peripheral asks for it, at each yield (as if
// the NVIC took it then: an interrupt in the middle of a HAL call isn't
// simulated).
//
// x86-64 Linux only, without sanitizers (SimQuadSpi traps the register
// accesses with SIGSEGV and single-steps them).
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>
#include "stm32l4xx_hal.h"
#include "SimQuadSpi.h"
#include "Stm32QspiBus.h"
#include "QspiNorFlash.h"
#include "LittleFsNor.h"

uint64_t g_simUs = 0;

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static QSPI_HandleTypeDef g_hqspi;
static sim::QuadSpi* g_qspi = nullptr;
static int g_irqs = 0, g_storms = 0;

// What the NVIC would do: the handler while the peripheral asks.
static void serviceIrq() {
    for (int i = 0; i < 100000; ++i) {
        g_qspi->step();
        if (!g_qspi->irqPending()) return;
        HAL_QSPI_IRQHandler(&g_hqspi);
        ++g_irqs;
    }
    ++g_storms;   // an interrupt that never goes away
}
static uint32_t clockFn(void*) { return static_cast<uint32_t>(g_simUs / 1000); }
static void yieldFn(void*) {
    g_simUs += 100;
    serviceIrq();
}

// ST's BSP_QSPI_Init(), before the high-performance switch.
static bool initHandle(uint32_t flashSizeLog2 = 23) {
    std::memset(&g_hqspi, 0, sizeof g_hqspi);
    g_hqspi.Instance = QUADSPI;
    g_hqspi.Init.ClockPrescaler = 2;
    g_hqspi.Init.FifoThreshold = 4;
    g_hqspi.Init.SampleShifting = QSPI_SAMPLE_SHIFTING_HALFCYCLE;
    g_hqspi.Init.FlashSize = flashSizeLog2 - 1;
    g_hqspi.Init.ChipSelectHighTime = QSPI_CS_HIGH_TIME_1_CYCLE;
    g_hqspi.Init.ClockMode = QSPI_CLOCK_MODE_0;
    return HAL_QSPI_Init(&g_hqspi) == HAL_OK;
}

static QspiNorFlash::Config config() {
    QspiNorFlash::Config c;
    c.yield = yieldFn;
    c.now = clockFn;
    return c;
}

struct Rig {
    SimQspiChip chip;
    sim::QuadSpi qspi;
    Stm32QspiBus bus;
    QspiNorFlash flash;
    explicit Rig(uint32_t jedec = 0xC22817, uint32_t sizeLog2 = 23)
        : chip(jedec, 1u << 23, g_simUs), qspi(chip, g_simUs), bus(&g_hqspi, Stm32QspiBus::Prescalers{2, 1}),
          flash(bus, config()) {
        g_qspi = &qspi;
        initHandle(sizeLog2);
    }
    bool chipClean() const { return chip.misuse == 0 && chip.tooFast == 0 && chip.early == 0; }
    bool periphClean() const {
        return qspi.drOverruns == 0 && qspi.drUnderruns == 0 && qspi.startsWhileDisabled == 0 && qspi.ignoredOther == 0 &&
               g_storms == 0;
    }
};

static std::vector<uint8_t> pattern(size_t n, uint32_t seed) {
    std::vector<uint8_t> v(n);
    std::mt19937 r(seed);
    for (auto& b : v) b = static_cast<uint8_t>(r());
    return v;
}

static void startAndData() {
    std::printf("start-up and data through ST's HAL\n");
    Rig r;
    check(g_hqspi.State == HAL_QSPI_STATE_READY && r.qspi.clockHz() == 26666666, "HAL_QSPI_Init as ST's BSP: 26.7 MHz");
    check(r.flash.begin() && r.flash.size() == (8u << 20) && r.flash.quadMode() && r.flash.highPerformance(),
          "begin(): MX25R6435F, quad, high performance");
    check(r.qspi.clockHz() == 40000000 && g_hqspi.Init.ClockPrescaler == 1, "  then 40 MHz (prescaler 1)");
    check((r.chip.srNv & 0x40) && (r.chip.cr2 & 0x02) && r.chip.statusWrites == 1, "  QE and L/H written");
    check(r.chipClean() && r.periphClean() && r.qspi.transferErrors == 0, "  nothing refused by chip or peripheral");
    const auto data = pattern(5000, 3);
    std::vector<uint8_t> back(5000, 0);
    const int aborts0 = r.qspi.aborts;
    check(r.flash.erase(0x20000) && r.flash.erase(0x21000) && r.flash.program(0x20000 + 33, data.data(), 5000),
          "two erases and 5000 bytes programmed");
    check(r.flash.read(0x20000 + 33, back.data(), 5000) && back == data, "read back right");
    check(std::memcmp(&r.chip.mem[0x20000 + 33], data.data(), 5000) == 0, "  the chip's cells hold it");
    check(r.qspi.erratumBytes > 0 && r.qspi.aborts > aborts0 && r.periphClean(),
          "  the L475's extra FIFO bytes after each read, cleared by the HAL's abort");
    const Stm32QspiBus::Stats st = r.bus.stats();
    check(st.failures == 0 && st.halErrors == 0 && st.reinits == 0 && st.aborts == 0, "  the bus: no failures");
    check(r.chip.count[0x38] == 20 && r.chip.count[0xEB] == 2 && r.qspi.polls >= 22,
          "  38h and EBh, the busy bit polled by the peripheral");
    std::printf("    (%d interrupts, %d status polls, %d writes ignored while busy)\n", g_irqs, r.qspi.polls,
                r.qspi.ignoredWrites);

    // Deep power-down and back.
    uint8_t b[8];
    check(r.flash.powerDown() && r.chip.asleep && r.flash.read(0x20000 + 33, b, 8) && !r.chip.asleep &&
              std::memcmp(b, data.data(), 8) == 0 && r.chipClean(),
          "deep power-down, woken by the next read");

    r.qspi.readErratum = false;
    check(r.flash.read(0x20000 + 33, back.data(), 5000) && back == data, "without the erratum too");
}

static void faults() {
    std::printf("faults\n");
    {
        Rig r;
        check(r.flash.begin(), "begin()");
        uint8_t b[64];
        r.qspi.hang = true;
        check(!r.flash.read(0, b, 64) && r.flash.error() == QspiNorFlash::Error::Bus && r.bus.stats().aborts == 1,
              "a peripheral that never ends: Bus, aborted");
        check(r.bus.lastOpFailed() && !r.bus.isBusy(), "  the bus says the aborted operation failed");
        r.qspi.hang = false;
        check(r.flash.read(0, b, 64) && g_hqspi.State == HAL_QSPI_STATE_READY, "then it works again");
        r.qspi.failNext = true;
        check(!r.flash.read(0, b, 64) && r.flash.error() == QspiNorFlash::Error::Bus &&
                  r.bus.stats().failures == 1,
              "a transfer error (TEF): the HAL's ErrorCallback, Bus");
        check(r.flash.read(0, b, 64), "then it works again");
        const int failures0 = r.bus.stats().failures;
        HAL_QSPI_ErrorCallback(&g_hqspi);   // nothing of ours under way
        check(r.bus.stats().failures == failures0 && !r.bus.lastOpFailed() && !r.bus.isBusy(),
              "a completion with nothing under way is ignored");
        r.chip.stuckBusy = true;
        const uint64_t t0 = g_simUs;
        const auto data = pattern(16, 1);
        check(!r.flash.erase(0x1000) && r.flash.error() == QspiNorFlash::Error::Timeout && g_simUs - t0 >= 399000,
              "a chip stuck busy: the automatic poll aborted after the timeout");
        r.chip.stuckBusy = false;
        check(r.flash.erase(0x1000) && r.flash.program(0x1000, data.data(), 16) && g_hqspi.State == HAL_QSPI_STATE_READY,
              "then it works again");
        check(r.periphClean(), "  nothing the peripheral refused");
    }
    {
        Rig r(0xC22817, 21);   // the handle told 2 MB
        check(r.flash.begin(), "begin() with FSIZE for 2 MB");
        uint8_t b[16];
        check(r.flash.read(0x1000, b, 16), "a read inside 2 MB");
        check(!r.flash.read(0x300000, b, 16) && r.flash.error() == QspiNorFlash::Error::Bus &&
                  r.qspi.transferErrors == 1,
              "a read beyond FSIZE: the peripheral's transfer error, Bus");
    }
    {
        Rig r;
        r.chip.absent = true;
        check(!r.flash.begin() && r.flash.error() == QspiNorFlash::Error::NoChip, "no chip: NoChip");
    }
}

// LFS_NO_MALLOC: each open file brings its own cache.
static uint8_t g_fileBuf[LittleFsNor::kCacheBytes];
static int openFile(LittleFsNor& fs, lfs_file_t* f, const char* name, int flags) {
    static struct lfs_file_config fc;
    std::memset(&fc, 0, sizeof fc);
    fc.buffer = g_fileBuf;
    return lfs_file_opencfg(fs.lfs(), f, name, flags, &fc);
}

static void littleFs() {
    std::printf("LittleFS through ST's HAL\n");
    Rig r;
    LittleFsNor::Config fc;
    LittleFsNor fs(r.flash, fc);
    check(r.flash.begin() && fs.mount() && fs.blockCount() == 2048, "formatted and mounted: 2048 blocks");
    std::string text(6000, ' ');
    for (size_t i = 0; i < text.size(); ++i) text[i] = static_cast<char>('a' + i % 26);
    lfs_file_t f;
    bool ok = openFile(fs, &f, "log/2026-12.csv", LFS_O_WRONLY | LFS_O_CREAT) < 0;   // no such directory
    ok = !ok ? false : lfs_mkdir(fs.lfs(), "log") == 0 &&
                       openFile(fs, &f, "log/2026-12.csv", LFS_O_WRONLY | LFS_O_CREAT) == 0 &&
                       lfs_file_write(fs.lfs(), &f, text.data(), text.size()) == static_cast<lfs_ssize_t>(text.size()) &&
                       lfs_file_close(fs.lfs(), &f) == 0;
    check(ok, "a directory and a 6000 byte file");
    fs.unmount();
    LittleFsNor again(r.flash, fc);
    char buf[7000];
    lfs_ssize_t n = -1;
    if (again.mount() && openFile(again, &f, "log/2026-12.csv", LFS_O_RDONLY) == 0) {
        n = lfs_file_read(again.lfs(), &f, buf, sizeof buf);
        lfs_file_close(again.lfs(), &f);
    }
    check(n == static_cast<lfs_ssize_t>(text.size()) && std::string(buf, static_cast<size_t>(n)) == text,
          "remounted: read back right");
    check(r.chipClean() && r.periphClean() && r.bus.stats().failures == 0, "  nothing refused, no failures");
}

int main() {
    startAndData();
    faults();
    littleFs();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
