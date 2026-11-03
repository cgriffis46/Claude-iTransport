#pragma once
// Modbus as a master sees it: the request calls, the listener that gets
// each answer, the result codes and the CRC. Platform-free.
//
// A request is started with one of the read/write calls (false if the
// master is busy with another one: try again on the next main()) and is
// answered later through iModbusListener::onModbusComplete(), called from
// the master's main(): never from an interrupt, never re-entrantly. One
// master per RS485 bus, shared by every device on it.
//
// Frame layout and function codes 0x03/0x04/0x06 from general knowledge
// of the Modbus Application Protocol and Modbus over Serial Line specs
// (not read here); the CRC is checked against a published frame in
// modbus_rtu_master_test.
#include <stddef.h>
#include <stdint.h>

namespace modbus {

enum class Result : uint8_t {
    Ok = 0,
    Timeout,      // no (complete) answer in time
    CrcError,     // an answer came, its CRC is wrong
    BadResponse,  // wrong address, function, length or echo
    Exception,    // the slave answered with an exception code
};

class iModbusListener {
public:
    // exceptionCode is meaningful when r == Exception. The master is
    // already idle when this is called, so the listener may start its
    // next request from here.
    virtual void onModbusComplete(Result r, uint8_t exceptionCode, uint32_t nowMs) = 0;

protected:
    ~iModbusListener() = default;
};

class iModbusMaster {
public:
    virtual ~iModbusMaster() = default;

    // dest must stay valid until the answer; it is written only on Ok.
    // count 1..125. slave 1..247 (no broadcast: an answer is expected).
    virtual bool readHoldingRegisters(uint8_t slave, uint16_t start, uint16_t count,
                                      uint16_t* dest, iModbusListener& l) = 0;
    virtual bool readInputRegisters(uint8_t slave, uint16_t start, uint16_t count,
                                    uint16_t* dest, iModbusListener& l) = 0;
    virtual bool writeSingleRegister(uint8_t slave, uint16_t reg, uint16_t value,
                                     iModbusListener& l) = 0;
    virtual bool busy() const = 0;

    // Polled by the owner: sends a queued request, collects the answer,
    // times it out. Never waits.
    virtual void main(uint32_t nowMs) = 0;
};

// CRC-16/MODBUS: polynomial 0xA001 reflected, initial 0xFFFF, sent low
// byte first.
inline uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t crc = 0xFFFF;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; ++i)
            crc = (crc & 1u) ? static_cast<uint16_t>((crc >> 1) ^ 0xA001u)
                             : static_cast<uint16_t>(crc >> 1);
    }
    return crc;
}

}  // namespace modbus
