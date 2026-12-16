#pragma once
// Modbus TCP, the server's side: one request ADU in, one response ADU out.
// Pure logic: no sockets, no RTOS, no allocation (xModbusTcpServer runs it
// on a connection; a test runs it on bytes).
//
// The frame (Modbus Messaging on TCP/IP Implementation Guide V1.0b and the
// Modbus Application Protocol V1.1b3, general knowledge, not re-read here):
//   MBAP header, 7 bytes: transaction id (2), protocol id (2, always 0),
//   length (2: the unit id and the PDU after it, so 2..254), unit id (1);
//   then the PDU: function code (1) and its data.
// Modbus is big-endian on the wire (unlike CIP: this codebase's
// little-endian rule is CIP's, and doesn't apply here).
//
// Served: 0x01 Read Coils, 0x02 Read Discrete Inputs (1..2000 bits),
// 0x03 Read Holding Registers, 0x04 Read Input Registers (1..125
// registers). Everything else, writes included, gets exception 01 (illegal
// function): this server only reads, by the owner's choice (2026-12-15).
// Modbus has no authentication; Modbus/TCP Security (TLS on port 802,
// roles in the client's certificate) is the way to add writes later.
//
// Exceptions (the function code with bit 7 set, then a code):
//   01 illegal function, 02 illegal data address (any address of the range
//   unmapped, or the range past 65535), 03 illegal data value (a quantity
//   out of range or a request of the wrong length), 04 server device failure
//   (a tag that can't be read or doesn't fit its register type).
#include <stddef.h>
#include <stdint.h>

namespace mbtcp {

enum class Table : uint8_t {
    Coils,              // 0x01 (0xxxx)
    DiscreteInputs,     // 0x02 (1xxxx)
    InputRegisters,     // 0x04 (3xxxx)
    HoldingRegisters,   // 0x03 (4xxxx)
};

enum Exception : uint8_t {
    kOk                  = 0,
    kIllegalFunction     = 0x01,
    kIllegalDataAddress  = 0x02,
    kIllegalDataValue    = 0x03,
    kServerDeviceFailure = 0x04,
};

constexpr size_t kMbapBytes   = 7;     // header with the unit id
constexpr size_t kMaxAduBytes = 260;   // 7 + a 253 byte PDU
constexpr uint16_t kMaxReadBits = 2000;
constexpr uint16_t kMaxReadRegisters = 125;

// Where the values come from. Addresses are the PDU's, starting at 0.
// Called from the connection's thread; several connections may call at
// once, so an implementation shared between servers must be thread safe.
class iModbusData {
public:
    virtual ~iModbusData() {}
    // count bits from address into out, packed as Modbus sends them: bit
    // 0 of out[0] is the first, unused high bits of the last byte 0.
    // Returns kOk or an exception code.
    virtual uint8_t readBits(Table table, uint16_t address, uint16_t count, uint8_t* out) = 0;
    // count registers from address into out.
    virtual uint8_t readRegisters(Table table, uint16_t address, uint16_t count, uint16_t* out) = 0;
};

// How long the ADU at the front of buf is, once enough has arrived:
//   > 0  the whole ADU's length (it may not all be here yet: compare with have)
//   0    fewer than 6 bytes: not known yet
//   -1   not Modbus TCP (protocol id not 0, or a length outside 2..254):
//        the connection should be closed, as nothing after it can be framed.
int32_t aduLength(const uint8_t* buf, size_t have);

struct Stats {
    uint32_t requests;     // ADUs answered
    uint32_t exceptions;   // of those, with an exception
};

// Answers the whole ADU req (len from aduLength()) into resp (at least
// kMaxAduBytes). Returns the response's length; 0 if req isn't a whole,
// valid ADU (nothing to send). stats may be null.
size_t handleAdu(iModbusData& data, const uint8_t* req, size_t len, uint8_t* resp, size_t cap,
                 Stats* stats = nullptr);

} // namespace mbtcp
