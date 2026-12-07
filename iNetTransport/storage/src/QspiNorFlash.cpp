#include "QspiNorFlash.h"

namespace {
// ST's mx25r6435f.h.
constexpr uint8_t kNop = 0x00;
constexpr uint8_t kResetEnable = 0x66, kReset = 0x99;
constexpr uint8_t kJedecId = 0x9F;
constexpr uint8_t kReadStatus = 0x05, kReadConfig = 0x15, kWriteStatus = 0x01, kReadSecurity = 0x2B;
constexpr uint8_t kWriteEnable = 0x06;
constexpr uint8_t kFastRead = 0x0B, kQuadIoRead = 0xEB;
constexpr uint8_t kPageProgram = 0x02, kQuadPageProgram = 0x38;
constexpr uint8_t kSectorErase = 0x20;
constexpr uint8_t kDeepPowerDown = 0xB9;
constexpr uint8_t kSrWip = 0x01, kSrWel = 0x02, kSrBp = 0x3C, kSrQe = 0x40;
constexpr uint8_t kCr2HighPerformance = 0x02;
constexpr uint8_t kSecProgramFail = 0x20, kSecEraseFail = 0x40;
constexpr uint8_t kAltNoPerformanceEnhance = 0xAA;
constexpr uint8_t kDummyFastRead = 8, kDummyQuadIoRead = 4;
constexpr uint8_t kMacronix = 0xC2, kMx25rType = 0x28;
constexpr size_t kReadChunk = 4096;
constexpr uint32_t kPauseLooks = 1u << 20;   // a clock that never moves can't hold pause()

QspiCommand instruction(uint8_t op) {
    QspiCommand c;
    c.instruction = op;
    return c;
}

QspiCommand registerRead(uint8_t op) {
    QspiCommand c = instruction(op);
    c.dataLines = 1;
    return c;
}

QspiCommand addressed(uint8_t op, uint8_t lines, uint32_t addr) {
    QspiCommand c = instruction(op);
    c.addressLines = lines;
    c.addressBytes = 3;
    c.address = addr;
    return c;
}
}  // namespace

// Starts an operation (waiting for the bus if it is still busy), then waits
// for it to end. A poll has its own timeout; it is aborted when that passes.
bool QspiNorFlash::run(Op op, const QspiCommand& c, uint8_t* buf, size_t len, uint8_t mask, uint8_t match,
                       uint32_t timeoutMs) {
    const uint32_t start = nowMs();
    for (;;) {
        bool started = false;
        switch (op) {
            case Op::Command: started = bus_.beginCommand(c); break;
            case Op::Read: started = bus_.beginRead(c, buf, len); break;
            case Op::Write: started = bus_.beginWrite(c, buf, len); break;
            case Op::Poll: started = bus_.beginPoll(c, mask, match, cfg_.pollInterval); break;
        }
        if (started) break;
        ++looks_;
        if (nowMs() - start >= cfg_.busTimeoutMs) return fail(Error::Bus);
        yield();
    }
    const uint32_t began = nowMs();
    const uint32_t limit = op == Op::Poll ? timeoutMs : cfg_.busTimeoutMs;
    while (bus_.isBusy()) {
        ++looks_;
        if (nowMs() - began >= limit) {
            bus_.abort();
            return fail(op == Op::Poll ? Error::Timeout : Error::Bus);
        }
        yield();
    }
    return bus_.lastOpFailed() ? fail(Error::Bus) : true;
}

bool QspiNorFlash::simple(uint8_t op) {
    return run(Op::Command, instruction(op), nullptr, 0);
}

bool QspiNorFlash::readReg(uint8_t op, uint8_t* buf, size_t len) {
    return run(Op::Read, registerRead(op), buf, len);
}

// The controller polls the busy bit; the CPU yields meanwhile.
bool QspiNorFlash::waitReady(uint32_t timeoutMs) {
    return run(Op::Poll, registerRead(kReadStatus), nullptr, 0, kSrWip, 0, timeoutMs);
}

// Write enable, checked: a chip that won't set WEL is write-protected. A
// busy chip ignores it (what a failed wait or another master leaves): it
// is let finish, then asked again.
bool QspiNorFlash::writeEnable() {
    uint8_t sr = 0;
    if (!simple(kWriteEnable) || !readReg(kReadStatus, &sr, 1)) return false;
    if (!(sr & kSrWel) && (sr & kSrWip)) {
        if (!waitReady(cfg_.eraseTimeoutMs) || !simple(kWriteEnable) || !readReg(kReadStatus, &sr, 1)) return false;
    }
    return (sr & kSrWel) ? true : fail(Error::WriteProtected);
}

// After a program or an erase: a Macronix part says in its security
// register whether it worked.
bool QspiNorFlash::checkFail(uint8_t bit, Error e) {
    if (!macronix_) return true;
    uint8_t sec = 0;
    if (!readReg(kReadSecurity, &sec, 1)) return false;
    return (sec & bit) ? fail(e) : true;
}

// At least 1 ms by the clock (it moved twice), else 20 yields.
void QspiNorFlash::pause() {
    if (!cfg_.now) {
        for (int i = 0; i < 20; ++i) yield();
        return;
    }
    const uint32_t start = nowMs();
    for (uint32_t i = 0; i < kPauseLooks && nowMs() - start < 2; ++i) yield();
}

// CS# pulsed by a NOP wakes an MX25R from deep power-down (ST's BSP); a
// chip awake ignores it.
bool QspiNorFlash::wake() {
    if (!asleep_) return true;
    if (!simple(kNop)) return false;
    pause();
    asleep_ = false;
    return true;
}

bool QspiNorFlash::readId(uint8_t id[3]) {
    id[0] = id[1] = id[2] = 0;
    return readReg(kJedecId, id, 3);
}

bool QspiNorFlash::configure() {
    uint8_t reg[3] = {0, 0, 0};   // SR, CR1, CR2
    const size_t n = mx25r_ ? 3 : 1;
    if (!readReg(kReadStatus, &reg[0], 1)) return false;
    if (mx25r_ && !readReg(kReadConfig, &reg[1], 2)) return false;

    uint8_t want[3] = {static_cast<uint8_t>(reg[0] & ~kSrBp), reg[1], reg[2]};
    if (quad_) want[0] |= kSrQe;
    if (mx25r_) {
        if (cfg_.highPerformance) want[2] |= kCr2HighPerformance;
        else want[2] &= static_cast<uint8_t>(~kCr2HighPerformance);
    }
    bool same = true;
    for (size_t i = 0; i < n; ++i) same = same && reg[i] == want[i];
    if (!same) {
        ++statusWrites_;
        QspiCommand w = instruction(kWriteStatus);
        w.dataLines = 1;
        if (!writeEnable() || !run(Op::Write, w, want, n) || !waitReady(cfg_.statusTimeoutMs)) return false;
        if (!readReg(kReadStatus, &reg[0], 1)) return false;
        if (mx25r_ && !readReg(kReadConfig, &reg[1], 2)) return false;
        for (size_t i = 0; i < n; ++i) {
            if (reg[i] != want[i]) return fail(Error::WriteProtected);
        }
    }
    hp_ = mx25r_ && cfg_.highPerformance;
    return true;
}

bool QspiNorFlash::begin() {
    error_ = Error::None;
    size_ = 0;
    jedec_ = 0;
    quad_ = hp_ = macronix_ = mx25r_ = false;
    bus_.setFastClock(false);

    // Awake, reset (whatever it was doing), then who it is. A chip still
    // waking reads as none: wake it and ask once more.
    asleep_ = true;
    uint8_t id[3];
    if (!wake() || !simple(kResetEnable) || !simple(kReset)) return false;
    pause();
    if (!readId(id)) return false;
    if (id[0] == 0x00 || id[0] == 0xFF) {
        asleep_ = true;
        if (!wake() || !readId(id)) return false;
    }
    jedec_ = (static_cast<uint32_t>(id[0]) << 16) | (static_cast<uint32_t>(id[1]) << 8) | id[2];
    if (id[0] == 0x00 || id[0] == 0xFF || id[2] < 0x11 || id[2] > 0x1F) return fail(Error::NoChip);
    if (id[2] > 0x18) return fail(Error::TooBig);   // over 16 MB needs 4-byte addresses
    if (!waitReady(cfg_.resetTimeoutMs)) return false;

    macronix_ = id[0] == kMacronix;
    mx25r_ = macronix_ && id[1] == kMx25rType;
    quad_ = macronix_ && cfg_.quad;
    if (!configure()) return false;
    size_ = 1u << id[2];
    if (hp_) bus_.setFastClock(true);
    return true;
}

bool QspiNorFlash::read(uint32_t addr, void* buf, size_t len) {
    if (size_ == 0) return fail(Error::NoChip);
    if (addr >= size_ || len > size_ - addr) return fail(Error::Range);
    if (!wake()) return false;
    uint8_t* p = static_cast<uint8_t*>(buf);
    while (len) {
        const size_t n = len < kReadChunk ? len : kReadChunk;
        QspiCommand c;
        if (quad_) {
            c = addressed(kQuadIoRead, 4, addr);
            c.altLines = 4;
            c.altBytes = 1;
            c.alt = kAltNoPerformanceEnhance;
            c.dummyCycles = kDummyQuadIoRead;
            c.dataLines = 4;
        } else {
            c = addressed(kFastRead, 1, addr);
            c.dummyCycles = kDummyFastRead;
            c.dataLines = 1;
        }
        if (!run(Op::Read, c, p, n)) return false;
        addr += static_cast<uint32_t>(n);
        p += n;
        len -= n;
    }
    return true;
}

bool QspiNorFlash::program(uint32_t addr, const void* data, size_t len) {
    if (size_ == 0) return fail(Error::NoChip);
    if (addr >= size_ || len > size_ - addr) return fail(Error::Range);
    if (!wake()) return false;
    const uint8_t* p = static_cast<const uint8_t*>(data);
    while (len) {
        // Within one page: a program past a page's end wraps to its start.
        const uint32_t room = kPageBytes - (addr % kPageBytes);
        const size_t n = len < room ? len : room;
        QspiCommand c = quad_ ? addressed(kQuadPageProgram, 4, addr) : addressed(kPageProgram, 1, addr);
        c.dataLines = quad_ ? 4 : 1;
        if (!writeEnable() || !run(Op::Write, c, const_cast<uint8_t*>(p), n) ||
            !waitReady(cfg_.programTimeoutMs) || !checkFail(kSecProgramFail, Error::ProgramFailed)) {
            return false;
        }
        addr += static_cast<uint32_t>(n);
        p += n;
        len -= n;
    }
    return true;
}

bool QspiNorFlash::erase(uint32_t addr) {
    if (size_ == 0) return fail(Error::NoChip);
    if (addr >= size_) return fail(Error::Range);
    if (!wake()) return false;
    return writeEnable() &&
           run(Op::Command, addressed(kSectorErase, 1, addr - addr % kSectorBytes), nullptr, 0) &&
           waitReady(cfg_.eraseTimeoutMs) && checkFail(kSecEraseFail, Error::EraseFailed);
}

bool QspiNorFlash::powerDown() {
    if (size_ == 0) return fail(Error::NoChip);
    if (asleep_) return true;
    // A busy chip ignores the command (general knowledge).
    if (!waitReady(cfg_.eraseTimeoutMs)) return false;
    asleep_ = true;   // even if it fails: the next access sends a NOP, harmless to a chip awake
    return simple(kDeepPowerDown);
}
