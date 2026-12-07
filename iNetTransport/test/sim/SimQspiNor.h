// A Macronix MX25R6435F (or a chip with another JEDEC ID) for the host
// tests, at the level of its commands on a quad-SPI bus (SimQspiChip), and
// a quad-SPI controller in indirect mode over it (SimQspiBus, an iQspiBus),
// timed by the test's clock in microseconds.
//
// The chip follows what ST's BSP and mx25r6435f.h say it does (commands,
// line modes, dummy cycles, the status, configuration and security bits);
// what isn't there is general knowledge and the timings are made up:
//  - every command is checked against its line modes, address bytes,
//    alternate bytes and dummy cycles; a wrong one is ignored (reads 0xFF)
//    and counted in `misuse`. Quad commands (EBh, 38h) need QE set (IO2 and
//    IO3 are WP# and HOLD# otherwise);
//  - over `lpMaxHz` (33 MHz here, made up) without the L/H switch set it
//    reads garbage (each byte inverted) and ignores writes: `tooFast`;
//  - while busy only 00h, 05h, 2Bh, 66h and 99h are taken (misuse otherwise);
//  - programs, erases and status writes without WEL are ignored (misuse);
//    each clears WEL; BP bits other than 0 protect the whole chip here
//    (`protectedHits`), the real map is finer;
//  - SR's BP, QE and SRWD bits and CR1/CR2 survive a power cycle;
//    `statusWrites` counts the non-volatile writes;
//  - P_FAIL/E_FAIL (security register) set by `failProgram`/`failErase`,
//    cleared by the next program or erase;
//  - deep power-down (B9h): any command pulses CS# and wakes it, but is
//    itself ignored (counted in `asleepCommands` unless it is a NOP); it
//    answers nothing for `wakeUs` after (35 us, ST's comment): `early`;
//  - reset (66h then 99h) ends a program or erase, clears WEL, and the chip
//    answers nothing for `resetUs`;
//  - faults: absent (reads 0xFF, nothing happens), stuckBusy, a power cut
//    after `cutAfter` programs and erases (half of that program lands).
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <vector>
#include "iQspiBus.h"

class SimQspiChip {
public:
    SimQspiChip(uint32_t jedec, uint32_t size, const uint64_t& nowUs)
        : jedec(jedec), mem(size, 0xFF), now_(nowUs) {}

    uint32_t jedec;
    std::vector<uint8_t> mem;
    uint8_t  srNv = 0;              // BP0..3, QE, SRWD (WIP and WEL kept apart)
    uint8_t  cr1 = 0, cr2 = 0;
    uint8_t  sec = 0;
    bool     wel = false;
    bool     asleep = false;
    bool     absent = false;
    bool     srLocked = false;      // status writes ignored (SRWD with WP# low)
    bool     stuckBusy = false;
    bool     failProgram = false, failErase = false;
    uint32_t lpMaxHz = 33000000;
    uint32_t programUs = 800, eraseUs = 45000, statusUs = 12000, resetUs = 30, wakeUs = 35;
    long     cutAfter = -1;
    bool     dead = false;

    // ---- what happened ----
    int misuse = 0, tooFast = 0, early = 0, asleepCommands = 0, protectedHits = 0;
    int programs = 0, erases = 0, statusWrites = 0, resets = 0, powerDowns = 0, wakes = 0;
    std::map<uint8_t, int> count;   // commands taken, by instruction

    bool busy() const { return stuckBusy || now_ < busyUntil_; }
    uint8_t sr() const { return static_cast<uint8_t>((srNv & 0xFC) | (wel ? 2 : 0) | (busy() ? 1 : 0)); }

    void powerOn() {
        dead = false;
        cutAfter = -1;
        wel = false;
        asleep = false;
        busyUntil_ = 0;
        quietUntil_ = now_ + 100;   // tVSL, made up
        resetEnabled_ = false;
    }

    // One command as the bus carries it. Reads fill data (0xFF when nothing
    // answers).
    void transact(const QspiCommand& c, uint8_t* data, size_t len, bool write, uint32_t clockHz) {
        const bool reading = !write && c.dataLines != 0;
        if (reading) std::memset(data, 0xFF, len);
        if (absent || dead) return;
        const uint8_t op = c.instruction;
        if (asleep) {
            asleep = false;
            ++wakes;
            quietUntil_ = now_ + wakeUs;
            if (op != 0x00) ++asleepCommands;
            return;
        }
        if (now_ < quietUntil_) { ++early; return; }
        if (!shapeOk(c, len, write)) { ++misuse; return; }
        if (clockHz > lpMaxHz && !(cr2 & 0x02)) {
            ++tooFast;
            if (reading) { answer(c, data, len); for (size_t i = 0; i < len; ++i) data[i] = static_cast<uint8_t>(~data[i]); }
            return;
        }
        if (busy() && op != 0x00 && op != 0x05 && op != 0x2B && op != 0x66 && op != 0x99) { ++misuse; return; }
        const bool armed = resetEnabled_;   // 66h must come right before 99h
        resetEnabled_ = op == 0x66;
        if (reading) { answer(c, data, len); ++count[op]; return; }
        ++count[op];
        switch (op) {
            case 0x00: break;
            case 0x06: wel = true; break;
            case 0x04: wel = false; break;
            case 0x66: break;
            case 0x99:
                if (armed) {
                    ++resets;
                    wel = false;
                    busyUntil_ = 0;
                    quietUntil_ = now_ + resetUs;
                } else {
                    ++misuse;
                }
                break;
            case 0xB9: asleep = true; ++powerDowns; break;
            case 0x01:
                if (!wel) { ++misuse; break; }
                wel = false;
                if (srLocked) break;
                srNv = static_cast<uint8_t>(data[0] & 0xFC);
                if (len >= 2) cr1 = data[1];
                if (len >= 3) cr2 = data[2];
                ++statusWrites;
                busyUntil_ = now_ + statusUs;
                break;
            case 0x02: case 0x38: progOp(c.address, data, len); break;
            case 0x20: eraseOp(c.address); break;
            default: --count[op]; ++misuse; break;
        }
    }

private:
    struct Shape { uint8_t addr, alt, dummy, data; bool needsQe, rd, wr; };

    static bool shape(uint8_t op, Shape& s) {
        switch (op) {
            case 0x9F: case 0x05: case 0x15: case 0x2B: s = {0, 0, 0, 1, false, true, false}; return true;
            case 0x00: case 0x06: case 0x04: case 0x66: case 0x99: case 0xB9: s = {0, 0, 0, 0, false, false, false}; return true;
            case 0x01: s = {0, 0, 0, 1, false, false, true}; return true;
            case 0x0B: s = {1, 0, 8, 1, false, true, false}; return true;
            case 0xEB: s = {4, 4, 4, 4, true, true, false}; return true;
            case 0x02: s = {1, 0, 0, 1, false, false, true}; return true;
            case 0x38: s = {4, 0, 0, 4, true, false, true}; return true;
            case 0x20: s = {1, 0, 0, 0, false, false, false}; return true;
            default: return false;
        }
    }

    bool shapeOk(const QspiCommand& c, size_t len, bool write) const {
        Shape s;
        if (c.instructionLines != 1 || !shape(c.instruction, s)) return false;
        if (c.addressLines != s.addr || (s.addr && c.addressBytes != 3)) return false;
        if (c.altLines != s.alt || (s.alt && (c.altBytes != 1 || c.alt != 0xAA))) return false;
        if (c.dummyCycles != s.dummy || c.dataLines != s.data) return false;
        if (s.needsQe && !(srNv & 0x40)) return false;
        if (s.data && (len == 0 || (write ? !s.wr : !s.rd))) return false;
        if (c.instruction == 0x01 && len > 3) return false;
        if ((c.instruction == 0x9F && len > 3) || (c.instruction == 0x15 && len > 2)) return false;
        return true;
    }

    void answer(const QspiCommand& c, uint8_t* data, size_t len) {
        switch (c.instruction) {
            case 0x9F: {
                const uint8_t id[3] = {uint8_t(jedec >> 16), uint8_t(jedec >> 8), uint8_t(jedec)};
                std::memcpy(data, id, len);
                break;
            }
            case 0x05: for (size_t i = 0; i < len; ++i) data[i] = sr(); break;
            case 0x15: data[0] = cr1; if (len > 1) data[1] = cr2; break;
            case 0x2B: for (size_t i = 0; i < len; ++i) data[i] = sec; break;
            case 0x0B: case 0xEB:
                for (size_t i = 0; i < len; ++i) data[i] = mem[(c.address + i) % mem.size()];
                break;
        }
    }

    bool cut() {
        if (cutAfter == 0) { dead = true; return true; }
        if (cutAfter > 0) --cutAfter;
        return false;
    }

    void progOp(uint32_t addr, const uint8_t* data, size_t len) {
        if (!wel) { ++misuse; return; }
        wel = false;
        sec &= static_cast<uint8_t>(~0x60);
        if (srNv & 0x3C) { ++protectedHits; return; }
        if (failProgram) { sec |= 0x20; busyUntil_ = now_ + programUs; return; }
        const bool dying = cut();
        const size_t n = dying ? len / 2 : len;
        const uint32_t page = addr & ~0xFFu;
        for (size_t i = 0; i < n; ++i) mem[(page + ((addr + i) & 0xFF)) % mem.size()] &= data[i];
        ++programs;
        busyUntil_ = now_ + programUs;
    }

    void eraseOp(uint32_t addr) {
        if (!wel) { ++misuse; return; }
        wel = false;
        sec &= static_cast<uint8_t>(~0x60);
        if (srNv & 0x3C) { ++protectedHits; return; }
        if (failErase) { sec |= 0x40; busyUntil_ = now_ + eraseUs; return; }
        if (cut()) {   // half erased
            std::memset(&mem[addr & ~0xFFFu], 0xFF, 2048);
            return;
        }
        std::memset(&mem[(addr & ~0xFFFu) % mem.size()], 0xFF, 4096);
        ++erases;
        busyUntil_ = now_ + eraseUs;
    }

    const uint64_t& now_;
    uint64_t busyUntil_ = 0, quietUntil_ = 0;
    bool resetEnabled_ = false;
};

// The controller: each operation takes its bus time (the bits on the lines
// at the slow or fast clock), and a poll reads the status every interval
// until it matches. Faults: refuse (the next n begins refused), failNext
// (the next operation ends failed), hang (operations never end).
class SimQspiBus : public iQspiBus {
public:
    SimQspiBus(SimQspiChip& chip, const uint64_t& nowUs) : chip_(chip), now_(nowUs) {}

    uint32_t slowHz = 26666666, fastHz = 40000000;
    int  refuse = 0;
    bool failNext = false, hang = false;

    // ---- what happened ----
    int  begins = 0, beginsWhileBusy = 0, badCommands = 0, aborts = 0, polls = 0;
    bool fast = false;

    bool beginCommand(const QspiCommand& c) override { return start(c, nullptr, 0, true, false); }
    bool beginRead(const QspiCommand& c, uint8_t* buf, size_t len) override { return start(c, buf, len, false, false); }
    bool beginWrite(const QspiCommand& c, const uint8_t* data, size_t len) override {
        return start(c, const_cast<uint8_t*>(data), len, true, false);
    }
    bool beginPoll(const QspiCommand& c, uint8_t mask, uint8_t match, uint16_t interval) override {
        mask_ = mask;
        match_ = match;
        interval_ = interval;
        return start(c, nullptr, 1, false, true);
    }

    bool isBusy() const override { const_cast<SimQspiBus*>(this)->step(); return busy_; }
    bool lastOpFailed() const override { return failed_; }
    void abort() override {
        ++aborts;
        if (busy_) failed_ = true;
        busy_ = false;
    }
    void setFastClock(bool f) override { fast = f; }

    uint32_t hz() const { return fast ? fastHz : slowHz; }

private:
    bool start(const QspiCommand& c, uint8_t* data, size_t len, bool write, bool poll) {
        if (refuse > 0) { --refuse; return false; }
        if (busy_) { ++beginsWhileBusy; return false; }
        const bool lines = [&] {
            auto ok = [](uint8_t l) { return l == 0 || l == 1 || l == 2 || l == 4; };
            return ok(c.instructionLines) && ok(c.addressLines) && ok(c.altLines) && ok(c.dataLines) &&
                   c.dummyCycles <= 31 && (c.addressLines == 0 || (c.addressBytes >= 1 && c.addressBytes <= 4)) &&
                   (c.altLines == 0 || (c.altBytes >= 1 && c.altBytes <= 4));
        }();
        if (!lines || ((data != nullptr || poll) && c.dataLines == 0) || (c.dataLines != 0 && len == 0 && !poll) ||
            (!write && !poll && c.dataLines != 0 && data == nullptr)) {
            ++badCommands;
            return false;
        }
        ++begins;
        cmd_ = c;
        busy_ = true;
        failed_ = false;
        poll_ = poll;
        const uint64_t us = cyclesUs(c, poll ? 1 : len);
        if (poll) {
            ++polls;
            nextPoll_ = now_ + us;
        } else {
            chip_.transact(c, data, len, write, hz());
            endAt_ = now_ + us;
        }
        if (failNext) { failNext = false; failAtEnd_ = true; }
        return true;
    }

    uint64_t cyclesUs(const QspiCommand& c, size_t len) const {
        uint64_t cycles = c.instructionLines ? 8 / c.instructionLines : 0;
        if (c.addressLines) cycles += 8u * c.addressBytes / c.addressLines;
        if (c.altLines) cycles += 8u * c.altBytes / c.altLines;
        cycles += c.dummyCycles;
        if (c.dataLines) cycles += 8u * len / c.dataLines;
        return (cycles * 1000000u + hz() - 1) / hz() + 1;   // and a little for CS#
    }

    void step() {
        if (!busy_ || hang) return;
        if (poll_) {
            while (busy_ && nextPoll_ <= now_) {
                uint8_t b = 0xFF;
                chip_.transact(cmd_, &b, 1, false, hz());
                if ((b & mask_) == match_) busy_ = false;
                else nextPoll_ += cyclesUs(cmd_, 1) + interval_ * 1000000ull / hz();
            }
        } else if (now_ >= endAt_) {
            busy_ = false;
        }
        if (!busy_ && failAtEnd_) { failAtEnd_ = false; failed_ = true; }
    }

    SimQspiChip& chip_;
    const uint64_t& now_;
    QspiCommand cmd_;
    bool busy_ = false, failed_ = false, poll_ = false, failAtEnd_ = false;
    uint8_t mask_ = 0, match_ = 0;
    uint16_t interval_ = 0;
    uint64_t endAt_ = 0, nextPoll_ = 0;
};
