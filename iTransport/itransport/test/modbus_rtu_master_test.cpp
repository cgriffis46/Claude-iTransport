// Host test for ModbusRtuMaster over a simulated RS485 line with one or
// more slaves behind an iTransport. No HAL or RTOS needed:
//
//   g++ -std=c++17 -Wall -Wextra -I../inc modbus_rtu_master_test.cpp
//       ../src/ModbusRtuMaster.cpp -o modbus_rtu_master_test
#include <cstdio>
#include <cstring>
#include <deque>
#include <vector>
#include "ModbusRtuMaster.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- the line: an iTransport whose answers arrive after a delay -----------
struct SimSlave {
    uint8_t address = 1;
    uint16_t input[16] = {};
    uint16_t holding[16] = {};
    bool silent = false;
    bool badCrc = false;
    bool wrongAddress = false;
    bool shortCount = false;   // byte count says one register less
    uint8_t exception = 0;     // answer every request with this exception
};

class SimLine : public iTransport {
public:
    std::vector<SimSlave*> slaves;
    uint32_t now = 0;
    uint32_t replyDelayMs = 3;    // slave turnaround + frame time
    uint32_t bytesPerMs = 2;      // 19200 baud is ~1.9 bytes a ms
    bool echo = false;            // the transceiver hears its own request
    bool corruptEcho = false;
    int refuseWrites = 0;         // the next n write()s say busy
    std::vector<std::vector<uint8_t>> sent;
    std::vector<uint32_t> sentAt;

    bool write(const uint8_t* d, size_t n) override {
        if (refuseWrites > 0) { --refuseWrites; return false; }
        sent.emplace_back(d, d + n);
        sentAt.push_back(now);
        if (echo) {
            for (size_t i = 0; i < n; ++i)
                queue(now, static_cast<uint8_t>(corruptEcho && i == 3 ? d[i] ^ 1 : d[i]));
        }
        answer(d, n);
        return true;
    }
    void setRxSink(iTransportRxSink& s) override { sink = &s; }

    // Delivers what is due by `t`, a few bytes per ms as a UART would.
    void advance(uint32_t t) {
        now = t;
        while (!pending.empty() && pending.front().first <= now) {
            if (sink) sink->onByteReceived(pending.front().second);
            pending.pop_front();
        }
    }
    void inject(const std::vector<uint8_t>& bytes) { for (uint8_t b : bytes) queue(now, b); }
    bool idle() const { return pending.empty(); }

private:
    void queue(uint32_t start, uint8_t b) {
        const uint32_t at = pending.empty() || pending.back().first < start
                          ? start : pending.back().first;
        // one byte every 1/bytesPerMs ms, rounded into whole ms
        const uint32_t t = at + ((++serial_ % bytesPerMs) == 0 ? 1 : 0);
        pending.emplace_back(t, b);
    }
    void reply(std::vector<uint8_t> f, const SimSlave& s) {
        uint16_t crc = modbus::crc16(f.data(), f.size());
        if (s.badCrc) crc ^= 0x1234;
        f.push_back(static_cast<uint8_t>(crc));
        f.push_back(static_cast<uint8_t>(crc >> 8));
        const uint32_t start = (pending.empty() ? now : pending.back().first) + replyDelayMs;
        for (uint8_t b : f) queue(start, b);
    }
    void answer(const uint8_t* d, size_t n) {
        if (n != 8 || modbus::crc16(d, 6) != (d[6] | (d[7] << 8))) return;
        for (SimSlave* s : slaves) {
            if (s->address != d[0] || s->silent) continue;
            const uint8_t addr = s->wrongAddress ? static_cast<uint8_t>(s->address + 1) : s->address;
            const uint16_t a = static_cast<uint16_t>(d[2] << 8 | d[3]);
            const uint16_t b = static_cast<uint16_t>(d[4] << 8 | d[5]);
            if (s->exception) { reply({addr, static_cast<uint8_t>(d[1] | 0x80), s->exception}, *s); return; }
            if (d[1] == 0x03 || d[1] == 0x04) {
                const uint16_t* regs = d[1] == 0x03 ? s->holding : s->input;
                if (a + b > 16) { reply({addr, static_cast<uint8_t>(d[1] | 0x80), 0x02}, *s); return; }
                const uint16_t sendRegs = static_cast<uint16_t>(b - (s->shortCount ? 1 : 0));
                std::vector<uint8_t> f{addr, d[1], static_cast<uint8_t>(2 * sendRegs)};
                for (uint16_t i = 0; i < sendRegs; ++i) {
                    f.push_back(static_cast<uint8_t>(regs[a + i] >> 8));
                    f.push_back(static_cast<uint8_t>(regs[a + i]));
                }
                reply(f, *s);
            } else if (d[1] == 0x06) {
                if (a >= 16) { reply({addr, 0x86, 0x02}, *s); return; }
                s->holding[a] = b;
                reply(std::vector<uint8_t>(d, d + 6), *s);
            } else {
                reply({addr, static_cast<uint8_t>(d[1] | 0x80), 0x01}, *s);
            }
            return;
        }
    }

    iTransportRxSink* sink = nullptr;
    std::deque<std::pair<uint32_t, uint8_t>> pending;
    uint32_t serial_ = 0;
};

struct Listener : modbus::iModbusListener {
    int calls = 0;
    modbus::Result last = modbus::Result::Ok;
    uint8_t exc = 0;
    uint32_t at = 0;
    void onModbusComplete(modbus::Result r, uint8_t e, uint32_t nowMs) override {
        ++calls; last = r; exc = e; at = nowMs;
    }
};

// Runs master and line together until the listener is called or limit ms pass.
static bool runUntil(modbus::ModbusRtuMaster& m, SimLine& line, Listener& l, uint32_t& t,
                     uint32_t limit = 1000) {
    const int before = l.calls;
    for (uint32_t end = t + limit; t != end; ++t) {
        line.advance(t);
        m.main(t);
        if (l.calls != before) return true;
    }
    return false;
}

int main() {
    std::printf("CRC\n");
    {
        // A widely published frame: read holding registers 0..9 of slave 1
        // is 01 03 00 00 00 0A C5 CD.
        const uint8_t req[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x0A};
        check(modbus::crc16(req, 6) == 0xCDC5, "01 03 00 00 00 0A -> C5 CD");
    }

    std::printf("read input registers\n");
    {
        SimLine line; SimSlave s; line.slaves.push_back(&s);
        for (int i = 0; i < 16; ++i) s.input[i] = static_cast<uint16_t>(0x1100 + i);
        modbus::ModbusRtuMaster m(line);
        Listener l; uint16_t regs[6] = {};
        uint32_t t = 0;
        check(m.readInputRegisters(1, 2, 6, regs, l), "request accepted");
        check(m.busy(), "busy until answered");
        check(!m.readInputRegisters(1, 0, 1, regs, l), "a second request refused while busy");
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok, "answered Ok");
        check(regs[0] == 0x1102 && regs[5] == 0x1107, "registers big-endian, in order");
        const uint8_t want[] = {0x01, 0x04, 0x00, 0x02, 0x00, 0x06};
        check(line.sent.size() == 1 && std::memcmp(line.sent[0].data(), want, 6) == 0, "request on the wire");
        check(!m.busy() && m.counters().ok == 1, "idle, counted");
    }

    std::printf("holding registers, write single\n");
    {
        SimLine line; SimSlave s; s.address = 7; line.slaves.push_back(&s);
        modbus::ModbusRtuMaster m(line);
        Listener l; uint16_t r = 0; uint32_t t = 0;
        check(m.writeSingleRegister(7, 3, 0xA55A, l), "write accepted");
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok && s.holding[3] == 0xA55A, "written, echo checked");
        check(m.readHoldingRegisters(7, 3, 1, &r, l), "read back accepted");
        check(runUntil(m, line, l, t) && r == 0xA55A, "read back");
        check(line.sent.size() == 2 && l.at - 0 > 0, "two requests");
    }

    std::printf("refused arguments\n");
    {
        SimLine line; modbus::ModbusRtuMaster m(line); Listener l; uint16_t r[200];
        check(!m.readInputRegisters(0, 0, 1, r, l), "broadcast refused");
        check(!m.readInputRegisters(248, 0, 1, r, l), "address 248 refused");
        check(!m.readInputRegisters(1, 0, 0, r, l), "count 0 refused");
        check(!m.readInputRegisters(1, 0, 126, r, l), "count 126 refused");
        check(!m.readInputRegisters(1, 0, 1, nullptr, l), "no buffer refused");
        check(m.readInputRegisters(1, 0, 125, r, l), "count 125 accepted");
    }

    std::printf("faults\n");
    {
        SimLine line; SimSlave s; line.slaves.push_back(&s);
        modbus::ModbusRtuMaster m(line);
        Listener l; uint16_t r[2] = {0xBEEF, 0xBEEF}; uint32_t t = 0;

        s.silent = true;
        m.readInputRegisters(1, 0, 2, r, l);
        const uint32_t t0 = t;
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Timeout, "silent slave: Timeout");
        check(t - t0 >= 100 && t - t0 <= 102, "after responseTimeoutMs");
        s.silent = false;

        s.badCrc = true;
        m.readInputRegisters(1, 0, 2, r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::CrcError, "bad CRC: CrcError");
        s.badCrc = false;

        s.wrongAddress = true;
        m.readInputRegisters(1, 0, 2, r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::BadResponse, "other address: BadResponse");
        s.wrongAddress = false;

        s.shortCount = true;
        m.readInputRegisters(1, 0, 2, r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::BadResponse, "short byte count: BadResponse");
        s.shortCount = false;
        check(r[0] == 0xBEEF && r[1] == 0xBEEF, "destination untouched on every failure");

        s.exception = 0x02;
        m.readInputRegisters(1, 0, 2, r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Exception && l.exc == 0x02,
              "exception answer: Exception 02");
        s.exception = 0;

        line.inject({0x01, 0x04, 0xFF});  // garbage claiming 255 bytes
        m.readInputRegisters(1, 0, 2, r, l);
        line.advance(t); // the garbage arrives before the request goes: dropped
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok, "noise before a request dropped");

        const auto& c = m.counters();
        check(c.timeouts == 1 && c.crcErrors == 1 && c.badResponses == 2 && c.exceptions == 1 && c.ok == 1,
              "counters");
    }

    std::printf("an impossible byte count fails at once\n");
    {
        SimLine line; modbus::ModbusRtuMaster m(line); Listener l; uint16_t r[2]; uint32_t t = 0;
        m.readInputRegisters(1, 0, 2, r, l);
        line.advance(t); m.main(t);           // request sent
        line.inject({0x01, 0x04, 0xFF});      // a broken slave
        check(runUntil(m, line, l, t, 20) && l.last == modbus::Result::BadResponse, "BadResponse within 20 ms");
    }

    std::printf("write refused, gap kept\n");
    {
        SimLine line; SimSlave s; line.slaves.push_back(&s);
        modbus::ModbusRtuMaster m(line);
        Listener l; uint16_t r = 0; uint32_t t = 0;
        line.refuseWrites = 3;
        m.readInputRegisters(1, 0, 1, &r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok, "answered after three refusals");
        check(m.counters().writeRefused == 3 && line.sent.size() == 1, "refusals counted, sent once");

        // The next request is chained from the callback: it must still wait the gap.
        struct Chain : modbus::iModbusListener {
            modbus::ModbusRtuMaster* m; uint16_t r = 0; int calls = 0;
            void onModbusComplete(modbus::Result, uint8_t, uint32_t) override {
                if (++calls == 1) m->readInputRegisters(1, 0, 1, &r, *this);
            }
        } chain;
        chain.m = &m;
        m.readInputRegisters(1, 0, 1, &chain.r, chain);
        uint32_t done = 0;
        for (uint32_t end = t + 200; t != end; ++t) {
            line.advance(t); m.main(t);
            if (chain.calls == 1 && done == 0) done = t;
            if (chain.calls == 2) break;
        }
        check(chain.calls == 2, "chained request answered");
        check(line.sent.size() == 3, "three requests in all");
        check(line.sentAt[2] - done >= 5 && line.sentAt[2] - done <= 6,
              "the chained request waited the gap, no more");
        check(m.sleepHintMs(t) == modbus::ModbusRtuMaster::kNoDeadline, "idle: no deadline");
        m.readInputRegisters(1, 0, 1, &r, l);
        check(m.sleepHintMs(t) == 5, "pending: the gap");
        t += 5; line.advance(t); m.main(t);
        check(m.sleepHintMs(t) == 101, "awaiting: the timeout");
        runUntil(m, line, l, t);
    }

    std::printf("local echo\n");
    {
        SimLine line; SimSlave s; line.slaves.push_back(&s); line.echo = true;
        s.input[0] = 0x0102;
        modbus::ModbusRtuMaster::Config cfg; cfg.localEcho = true;
        modbus::ModbusRtuMaster m(line, cfg);
        Listener l; uint16_t r = 0; uint32_t t = 0;
        m.readInputRegisters(1, 0, 1, &r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok && r == 0x0102, "echo skipped");
        line.corruptEcho = true;
        m.readInputRegisters(1, 0, 1, &r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::BadResponse, "a wrong echo is a collision");

        // Without localEcho a write's echo would pass as its answer; with it,
        // the slave's own answer is what is checked.
        line.corruptEcho = false;
        s.silent = true;
        m.writeSingleRegister(1, 0, 5, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Timeout, "echo alone is not an answer");
    }

    std::printf("two slaves, one absent\n");
    {
        SimLine line; SimSlave a, b; a.address = 1; b.address = 2; b.silent = true;
        a.input[0] = 11;
        line.slaves = {&a, &b};
        modbus::ModbusRtuMaster m(line);
        Listener la, lb; uint16_t ra = 0, rb = 0; uint32_t t = 0;
        int okA = 0, toB = 0;
        for (int i = 0; i < 10; ++i) {
            m.readInputRegisters(2, 0, 1, &rb, lb);
            runUntil(m, line, lb, t);
            toB += lb.last == modbus::Result::Timeout;
            m.readInputRegisters(1, 0, 1, &ra, la);
            runUntil(m, line, la, t);
            okA += la.last == modbus::Result::Ok;
        }
        check(okA == 10 && toB == 10 && ra == 11, "the present one answers every time");
    }

    std::printf("tick wrap\n");
    {
        SimLine line; SimSlave s; line.slaves.push_back(&s);
        modbus::ModbusRtuMaster m(line);
        Listener l; uint16_t r = 0; uint32_t t = 0xFFFFFFF0u;
        m.readInputRegisters(1, 0, 1, &r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Ok, "answered across the wrap");
        s.silent = true;
        t = 0xFFFFFFC0u;
        const uint32_t t0 = t;
        m.readInputRegisters(1, 0, 1, &r, l);
        check(runUntil(m, line, l, t) && l.last == modbus::Result::Timeout && t - t0 >= 100 && t - t0 <= 107,
              "timeout across the wrap");
    }

    std::printf("ring overflow and wake\n");
    {
        SimLine line; modbus::ModbusRtuMaster m(line);
        int wakes = 0;
        m.setWake([](void* c) { ++*static_cast<int*>(c); }, &wakes);
        std::vector<uint8_t> flood(300, 0x55);
        line.inject(flood);
        line.advance(1000);
        check(wakes == 300, "woken on every byte");
        check(m.rxOverflows() == 300 - 256, "overflow counted");
        m.main(1000);  // idle: dropped
        line.inject({1});
        line.advance(1001);
        check(m.rxOverflows() == 300 - 256, "room again after main()");
    }

    if (g_failures) { std::printf("\n%d FAILED\n", g_failures); return 1; }
    std::printf("\nall passed\n");
    return 0;
}
