#include "ModbusTcp.h"

namespace mbtcp {

static uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }
static void putBe16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v >> 8);
    p[1] = static_cast<uint8_t>(v);
}

int32_t aduLength(const uint8_t* buf, size_t have) {
    if (have < 6) return 0;
    if (be16(buf + 2) != 0) return -1;   // protocol id: Modbus is 0
    const uint16_t len = be16(buf + 4);  // unit id + PDU
    if (len < 2 || len > kMaxAduBytes - 6) return -1;
    return static_cast<int32_t>(6 + len);
}

// The response header: the request's transaction and unit, length = unit + pdu.
static size_t finish(const uint8_t* req, uint8_t* resp, size_t pduLen) {
    resp[0] = req[0];
    resp[1] = req[1];
    resp[2] = 0;
    resp[3] = 0;
    putBe16(resp + 4, static_cast<uint16_t>(1 + pduLen));
    resp[6] = req[6];
    return kMbapBytes + pduLen;
}

static size_t exception(const uint8_t* req, uint8_t* resp, uint8_t fc, uint8_t code, Stats* stats) {
    if (stats) ++stats->exceptions;
    resp[kMbapBytes] = static_cast<uint8_t>(fc | 0x80);
    resp[kMbapBytes + 1] = code;
    return finish(req, resp, 2);
}

size_t handleAdu(iModbusData& data, const uint8_t* req, size_t len, uint8_t* resp, size_t cap,
                 Stats* stats) {
    const int32_t want = aduLength(req, len);
    if (want <= 0 || static_cast<size_t>(want) != len || cap < kMaxAduBytes) return 0;
    if (stats) ++stats->requests;

    const uint8_t* pdu = req + kMbapBytes;
    const size_t pduLen = len - kMbapBytes;
    const uint8_t fc = pdu[0];

    Table table;
    bool bits;
    switch (fc) {
    case 0x01: table = Table::Coils;            bits = true;  break;
    case 0x02: table = Table::DiscreteInputs;   bits = true;  break;
    case 0x03: table = Table::HoldingRegisters; bits = false; break;
    case 0x04: table = Table::InputRegisters;   bits = false; break;
    default:   return exception(req, resp, fc, kIllegalFunction, stats);   // writes included
    }

    // Every read is: address (2), quantity (2).
    if (pduLen != 5) return exception(req, resp, fc, kIllegalDataValue, stats);
    const uint16_t address = be16(pdu + 1);
    const uint16_t qty = be16(pdu + 3);
    const uint16_t maxQty = bits ? kMaxReadBits : kMaxReadRegisters;
    if (qty < 1 || qty > maxQty) return exception(req, resp, fc, kIllegalDataValue, stats);
    if (static_cast<uint32_t>(address) + qty > 0x10000u) {
        return exception(req, resp, fc, kIllegalDataAddress, stats);
    }

    uint8_t* out = resp + kMbapBytes;
    out[0] = fc;
    if (bits) {
        const uint8_t bytes = static_cast<uint8_t>((qty + 7) / 8);
        for (uint8_t i = 0; i < bytes; ++i) out[2 + i] = 0;
        const uint8_t code = data.readBits(table, address, qty, out + 2);
        if (code != kOk) return exception(req, resp, fc, code, stats);
        // Bits past qty in the last byte are 0, whatever the source left.
        if (qty % 8) out[1 + bytes] &= static_cast<uint8_t>((1u << (qty % 8)) - 1);
        out[1] = bytes;
        return finish(req, resp, 2u + bytes);
    }
    uint16_t regs[kMaxReadRegisters];
    const uint8_t code = data.readRegisters(table, address, qty, regs);
    if (code != kOk) return exception(req, resp, fc, code, stats);
    out[1] = static_cast<uint8_t>(qty * 2);
    for (uint16_t i = 0; i < qty; ++i) putBe16(out + 2 + 2 * i, regs[i]);
    return finish(req, resp, 2u + qty * 2u);
}

} // namespace mbtcp
