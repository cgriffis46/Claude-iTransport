// Host test for the Modbus TCP codec (ModbusTcp) and the tag map
// (ModbusTagMap): requests built byte by byte, responses checked byte by
// byte, over a made-up iTagSource.
//
// g++ -std=c++14 -Wall -Wextra -I../inc -I../../../iDisplay/hmi/inc modbus_tcp_test.cpp ../src/ModbusTcp.cpp ../src/ModbusTagMap.cpp -o modbus_tcp_test
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>
#include "ModbusTagMap.h"
#include "ModbusTcp.h"

using namespace mbtcp;
using idisplay::xTagValue;

static int g_failures = 0;
static int g_checks = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Tags by name; a tag can be made unreadable; find() counts its calls.
struct FakeTags : idisplay::iTagSource {
    std::vector<std::string> names;
    std::vector<xTagValue> values;
    std::vector<bool> readable;
    int finds = 0;
    void set(const std::string& n, xTagValue v) {
        for (size_t i = 0; i < names.size(); ++i) {
            if (names[i] == n) { values[i] = v; readable[i] = true; return; }
        }
        names.push_back(n); values.push_back(v); readable.push_back(true);
    }
    int32_t find(const char* name) override {
        ++finds;
        for (size_t i = 0; i < names.size(); ++i) if (names[i] == name) return static_cast<int32_t>(i);
        return -1;
    }
    bool read(int32_t h, xTagValue& out) override {
        if (h < 0 || static_cast<size_t>(h) >= values.size() || !readable[h]) return false;
        out = values[h];
        return true;
    }
};

typedef std::vector<uint8_t> Bytes;

static Bytes adu(uint16_t tid, uint8_t unit, const Bytes& pdu) {
    Bytes b = {static_cast<uint8_t>(tid >> 8), static_cast<uint8_t>(tid), 0, 0,
               static_cast<uint8_t>((pdu.size() + 1) >> 8), static_cast<uint8_t>(pdu.size() + 1), unit};
    b.insert(b.end(), pdu.begin(), pdu.end());
    return b;
}
static Bytes read(uint8_t fc, uint16_t addr, uint16_t qty, uint16_t tid = 1, uint8_t unit = 1) {
    return adu(tid, unit, {fc, static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr),
                           static_cast<uint8_t>(qty >> 8), static_cast<uint8_t>(qty)});
}
static Bytes ask(iModbusData& d, const Bytes& req, Stats* st = nullptr) {
    uint8_t resp[kMaxAduBytes];
    const size_t n = handleAdu(d, req.data(), req.size(), resp, sizeof resp, st);
    return Bytes(resp, resp + n);
}
// The response's PDU (after the 7 byte header), or empty.
static Bytes pduOf(const Bytes& r) { return r.size() > 7 ? Bytes(r.begin() + 7, r.end()) : Bytes(); }
static bool isEx(const Bytes& r, uint8_t fc, uint8_t code) {
    const Bytes p = pduOf(r);
    return p.size() == 2 && p[0] == (fc | 0x80) && p[1] == code;
}
// Register i of a register response; 0xDEAD if the response has no such register.
static uint16_t reg(const Bytes& r, size_t i) {
    if (r.size() < 11 + 2 * i) return 0xDEAD;
    return static_cast<uint16_t>((r[9 + 2 * i] << 8) | r[10 + 2 * i]);
}
static float f32(uint16_t hi, uint16_t lo) {
    const uint32_t raw = (static_cast<uint32_t>(hi) << 16) | lo;
    float f;
    std::memcpy(&f, &raw, 4);
    return f;
}

static void testFraming() {
    std::printf("framing\n");
    const Bytes r = read(3, 0, 1);
    check(aduLength(r.data(), 0) == 0 && aduLength(r.data(), 5) == 0, "fewer than 6 bytes: not known yet");
    check(aduLength(r.data(), 6) == 12 && aduLength(r.data(), 12) == 12, "length from the header: 6 + 6");
    Bytes bad = r;
    bad[3] = 1;
    check(aduLength(bad.data(), bad.size()) == -1, "protocol id 1: not Modbus TCP");
    bad = r;
    bad[4] = 0; bad[5] = 1;
    check(aduLength(bad.data(), bad.size()) == -1, "length 1 (a unit id and no PDU): refused");
    bad[5] = 0xFF;
    check(aduLength(bad.data(), bad.size()) == -1, "length 255: past the 260 byte ADU");
    bad[5] = 0xFE;
    check(aduLength(bad.data(), bad.size()) == 260, "length 254: the largest ADU, 260");
}

static const TagEntry kMap[] = {
    {Table::Coils,            0, TagType::Bool,    "run",     1},
    {Table::Coils,            1, TagType::Bool,    "alarm",   1},
    {Table::Coils,            2, TagType::Bool,    "level",   1},    // a number: not 0 is on
    {Table::DiscreteInputs,  10, TagType::Bool,    "door",    1},
    {Table::InputRegisters,   0, TagType::Float32, "t_c",     1},
    {Table::InputRegisters,   2, TagType::Int16,   "rh",      10},
    {Table::InputRegisters,   3, TagType::UInt16,  "count",   1},
    {Table::InputRegisters,   4, TagType::Int32,   "big",     1},
    {Table::InputRegisters,   6, TagType::UInt32,  "ubig",    1},
    {Table::InputRegisters,   8, TagType::Bool,    "run",     1},    // a bool as a register
    {Table::HoldingRegisters, 100, TagType::Int16, "sp",      1},
    {Table::InputRegisters, 65535, TagType::UInt16, "last",   1},
};
static const uint16_t kMapN = sizeof kMap / sizeof kMap[0];

static void fill(FakeTags& t) {
    t.set("run", xTagValue::boolean(true));
    t.set("alarm", xTagValue::boolean(false));
    t.set("level", xTagValue::num(3.5));
    t.set("door", xTagValue::boolean(true));
    t.set("t_c", xTagValue::num(21.5));
    t.set("rh", xTagValue::num(45.67));     // x10 = 456.7 -> 457
    t.set("count", xTagValue::num(65535));
    t.set("big", xTagValue::num(-100000));
    t.set("ubig", xTagValue::num(3000000000.0));
    t.set("sp", xTagValue::num(-5));
    t.set("last", xTagValue::num(7));
}

static void testReads() {
    std::printf("reads\n");
    FakeTags t;
    fill(t);
    ModbusTagMap m(t, kMap, kMapN);
    check(m.check() == ModbusTagMap::Check::Ok, "the map checks out");

    Bytes r = ask(m, read(1, 0, 3, 0x1234, 7));
    check(r.size() == 10 && r[0] == 0x12 && r[1] == 0x34 && r[2] == 0 && r[3] == 0 && r[4] == 0 && r[5] == 4 &&
              r[6] == 7,
          "coils: transaction and unit echoed, length 4");
    check(pduOf(r) == Bytes({1, 1, 0x05}), "coils 0..2: run on, alarm off, level 3.5 on -> 0b101");

    r = ask(m, read(2, 10, 1));
    check(pduOf(r) == Bytes({2, 1, 1}), "discrete input 10: door on");

    r = ask(m, read(4, 0, 9));
    check(r.size() == 7 + 2 + 18 && r[8] == 18, "input registers 0..8: 18 bytes");
    check(f32(reg(r, 0), reg(r, 1)) == 21.5f, "Float32 21.5, high word first");
    check(reg(r, 2) == 457, "Int16 45.67 x 10 = 456.7, rounded to 457");
    check(reg(r, 3) == 65535, "UInt16 65535");
    check(static_cast<int32_t>((reg(r, 4) << 16) | reg(r, 5)) == -100000, "Int32 -100000");
    check(((static_cast<uint32_t>(reg(r, 6)) << 16) | reg(r, 7)) == 3000000000u, "UInt32 3000000000");
    check(reg(r, 8) == 1, "a Bool in a register: 1");

    r = ask(m, read(4, 1, 1));
    check(reg(r, 0) == 0x0000 && f32(0x41AC, reg(r, 0)) == 21.5f, "the second half of a float alone: its low word");
    r = ask(m, read(3, 100, 1));
    check(reg(r, 0) == 0xFFFB, "holding register 100: Int16 -5");
    r = ask(m, read(4, 65535, 1));
    check(reg(r, 0) == 7, "register 65535, the last address");

    ModbusTagMap low(t, kMap, kMapN, false);
    r = ask(low, read(4, 0, 2));
    check(f32(reg(r, 1), reg(r, 0)) == 21.5f, "highWordFirst off: low word first");

    t.set("rh", xTagValue::num(-0.05));
    r = ask(m, read(4, 2, 1));
    check(reg(r, 0) == 0xFFFF, "-0.05 x 10 = -0.5, half away from zero: -1");
    t.set("rh", xTagValue::num(0.04));
    r = ask(m, read(4, 2, 1));
    check(reg(r, 0) == 0, "0.04 x 10 = 0.4: 0 (no -0 to worry about in an integer)");

    t.set("t_c", xTagValue::num(NAN));
    r = ask(m, read(4, 0, 2));
    check(std::isnan(f32(reg(r, 0), reg(r, 1))), "a NaN reading goes as a NaN float");
}

static void testExceptions() {
    std::printf("exceptions\n");
    FakeTags t;
    fill(t);
    ModbusTagMap m(t, kMap, kMapN);
    Stats st = {0, 0};

    check(isEx(ask(m, adu(1, 1, {0x05, 0, 0, 0xFF, 0}), &st), 0x05, kIllegalFunction), "0x05 write coil: 01");
    check(isEx(ask(m, adu(1, 1, {0x06, 0, 100, 0, 1})), 0x06, kIllegalFunction), "0x06 write register: 01");
    check(isEx(ask(m, adu(1, 1, {0x10, 0, 100, 0, 1, 2, 0, 1})), 0x10, kIllegalFunction), "0x10 write registers: 01");
    check(isEx(ask(m, adu(1, 1, {0x2B, 0x0E, 1, 0})), 0x2B, kIllegalFunction), "0x2B device identification: 01");
    check(st.requests == 1 && st.exceptions == 1, "stats count the request and its exception");

    check(isEx(ask(m, read(4, 10, 1)), 4, kIllegalDataAddress), "an unmapped register: 02");
    check(isEx(ask(m, read(4, 8, 3)), 4, kIllegalDataAddress), "a range running into a gap: 02");
    check(isEx(ask(m, read(3, 0, 1)), 3, kIllegalDataAddress), "holding 0 (input 0 is mapped, not holding): 02");
    check(isEx(ask(m, read(1, 10, 1)), 1, kIllegalDataAddress), "coil 10 (discrete input 10 is mapped): 02");
    check(isEx(ask(m, read(4, 65535, 2)), 4, kIllegalDataAddress), "65535 + 2 runs past the end: 02");

    check(isEx(ask(m, read(3, 100, 0)), 3, kIllegalDataValue), "quantity 0: 03");
    check(isEx(ask(m, read(3, 0, 126)), 3, kIllegalDataValue), "126 registers: 03");
    check(isEx(ask(m, read(1, 0, 2001)), 1, kIllegalDataValue), "2001 bits: 03");
    check(isEx(ask(m, adu(1, 1, {0x03, 0, 0, 0})), 3, kIllegalDataValue), "a read one byte short: 03");
    check(isEx(ask(m, adu(1, 1, {0x03, 0, 0, 0, 1, 0})), 3, kIllegalDataValue), "a read one byte long: 03");

    t.set("count", xTagValue::num(65536));
    check(isEx(ask(m, read(4, 3, 1)), 4, kServerDeviceFailure), "UInt16 65536: 04, never clamped");
    t.set("count", xTagValue::num(-1));
    check(isEx(ask(m, read(4, 3, 1)), 4, kServerDeviceFailure), "UInt16 -1: 04");
    t.set("count", xTagValue::num(NAN));
    check(isEx(ask(m, read(4, 3, 1)), 4, kServerDeviceFailure), "an integer from NaN: 04");
    t.set("count", xTagValue::num(1e40));
    t.set("t_c", xTagValue::num(1e40));
    check(isEx(ask(m, read(4, 0, 2)), 4, kServerDeviceFailure), "a float past float's range: 04");
    t.set("t_c", xTagValue::num(INFINITY));
    check(isEx(ask(m, read(4, 0, 2)), 4, kServerDeviceFailure), "infinity: 04");
    fill(t);
    t.readable[t.find("rh")] = false;
    check(isEx(ask(m, read(4, 0, 4)), 4, kServerDeviceFailure), "one unreadable tag in the range: 04");
    t.set("rh", xTagValue::none());
    check(isEx(ask(m, read(4, 2, 1)), 4, kServerDeviceFailure), "a tag with no value: 04");

    // Unanswerable ADUs: nothing sent.
    Bytes bad = read(3, 100, 1);
    bad[2] = 1;
    check(ask(m, bad).empty(), "protocol id 1: no answer");
    bad = read(3, 100, 1);
    check(ask(m, Bytes(bad.begin(), bad.end() - 1)).empty(), "an ADU cut short: no answer");
    uint8_t small[16];
    const Bytes ok = read(3, 100, 1);
    check(handleAdu(m, ok.data(), ok.size(), small, sizeof small) == 0, "a response buffer under 260 bytes: no answer");
}

static void testLookup() {
    std::printf("tags found by name\n");
    FakeTags t;
    ModbusTagMap m(t, kMap, kMapN);
    check(isEx(ask(m, read(3, 100, 1)), 3, kServerDeviceFailure), "a tag not registered yet: 04");
    const int before = t.finds;
    t.set("sp", xTagValue::num(42));
    Bytes r = ask(m, read(3, 100, 1));
    check(reg(r, 0) == 42 && t.finds == before + 1, "found once it exists");
    ask(m, read(3, 100, 1));
    ask(m, read(3, 100, 1));
    check(t.finds == before + 1, "then the handle is kept: no more find()s");
}

static void testCheck() {
    std::printf("map checks\n");
    FakeTags t;
    uint16_t bad = 0xFFFF;
    {
        const TagEntry e[] = {{Table::InputRegisters, 0, TagType::Float32, "a", 1},
                              {Table::InputRegisters, 1, TagType::Int16, "b", 1}};
        ModbusTagMap m(t, e, 2);
        check(m.check(&bad) == ModbusTagMap::Check::Overlap && bad == 1, "Int16 at 1 inside a float at 0..1: Overlap, entry 1");
    }
    {
        const TagEntry e[] = {{Table::InputRegisters, 0, TagType::Int16, "a", 1},
                              {Table::HoldingRegisters, 0, TagType::Int16, "b", 1},
                              {Table::Coils, 0, TagType::Bool, "c", 1},
                              {Table::DiscreteInputs, 0, TagType::Bool, "d", 1}};
        ModbusTagMap m(t, e, 4);
        check(m.check() == ModbusTagMap::Check::Ok, "address 0 in each of the four tables: no overlap");
    }
    {
        const TagEntry e[] = {{Table::Coils, 0, TagType::Int16, "a", 1}};
        ModbusTagMap m(t, e, 1);
        check(m.check() == ModbusTagMap::Check::BadType, "an Int16 coil: BadType");
    }
    {
        const TagEntry e[] = {{Table::InputRegisters, 0, TagType::Int16, "a", 0}};
        ModbusTagMap m(t, e, 1);
        check(m.check() == ModbusTagMap::Check::BadScale, "scale 0: BadScale");
    }
    {
        const TagEntry e[] = {{Table::InputRegisters, 65535, TagType::UInt32, "a", 1}};
        ModbusTagMap m(t, e, 1);
        check(m.check() == ModbusTagMap::Check::PastEnd, "a UInt32 at 65535: PastEnd");
    }
    {
        const TagEntry e[] = {{Table::InputRegisters, 0, TagType::Int16, "", 1}};
        ModbusTagMap m(t, e, 1);
        check(m.check() == ModbusTagMap::Check::NoName, "an empty name: NoName");
    }
    {
        ModbusTagMap m(t, kMap, ModbusTagMap::kMaxEntries + 1);
        check(m.check() == ModbusTagMap::Check::TooMany, "65 entries: TooMany");
    }
}

// Every quantity of bits from 1 to 24, from every start 0..2: the packing
// and the zeroed tail.
static void testBitPacking() {
    std::printf("bit packing\n");
    FakeTags t;
    static TagEntry e[40];
    static char names[40][8];
    for (int i = 0; i < 40; ++i) {
        std::snprintf(names[i], sizeof names[i], "b%d", i);
        e[i] = {Table::Coils, static_cast<uint16_t>(i), TagType::Bool, names[i], 1};
        t.set(names[i], xTagValue::boolean((i * 7 + 3) % 5 < 2));
    }
    ModbusTagMap m(t, e, 40);
    bool all = true;
    for (int start = 0; start <= 2; ++start) {
        for (int q = 1; q <= 24; ++q) {
            const Bytes r = ask(m, read(1, static_cast<uint16_t>(start), static_cast<uint16_t>(q)));
            const Bytes p = pduOf(r);
            const int bytes = (q + 7) / 8;
            if (static_cast<int>(p.size()) != 2 + bytes || p[1] != bytes) { all = false; continue; }
            for (int i = 0; i < bytes * 8; ++i) {
                const bool got = (p[2 + i / 8] >> (i % 8)) & 1;
                const bool want = i < q && ((start + i) * 7 + 3) % 5 < 2;
                if (got != want) all = false;
            }
        }
    }
    check(all, "1..24 coils from 0, 1 and 2: packed LSB first, tail bits 0");
}

int main() {
    testFraming();
    testReads();
    testExceptions();
    testLookup();
    testCheck();
    testBitPacking();
    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
