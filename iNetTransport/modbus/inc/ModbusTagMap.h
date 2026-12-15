#pragma once
// Modbus addresses mapped onto tags: an iModbusData over iDisplay's
// iTagSource (an xTagTable of the application's variables, or
// PLCTransport's PlcTagSource over its tag database), so a SCADA or HMI
// speaking Modbus TCP reads the same tags as the web page and the panel.
//
// The map is a const table the application writes (flash), one entry a tag:
//
//     static const mbtcp::TagEntry kMap[] = {
//         // table                          address  type                  tag         scale
//         {mbtcp::Table::InputRegisters,    0,       mbtcp::TagType::Float32, "t_c",     1},
//         {mbtcp::Table::InputRegisters,    2,       mbtcp::TagType::Int16,   "rh_pct",  10},  // 0.1 %
//         {mbtcp::Table::DiscreteInputs,    0,       mbtcp::TagType::Bool,    "wifi.up", 1},
//     };
//     static mbtcp::ModbusTagMap map(tags, kMap, 3);   // check() it once
//
// Types and what a read gives:
//   Bool                   coils/discrete inputs only: the tag's truth (a
//                          number: not 0); in registers: one register, 0 or 1
//   Int16/UInt16           one register: value x scale, rounded half away
//                          from zero; out of range is exception 04 (never
//                          clamped: a clamped value would lie)
//   Int32/UInt32/Float32   two registers. Word order: high word first by
//                          default (Modicon's convention; devices disagree,
//                          so highWordFirst can be turned off). Float32 is
//                          IEEE 754 single; NaN (no reading) is sent as NaN
// A tag that doesn't exist or can't be read now is exception 04. An address
// in the requested range that no entry covers is exception 02, as is a read
// of a coil/discrete input in a register table or the other way round (the
// four tables are separate address spaces). A read may start or end in the
// middle of a two-register value: that half is sent.
//
// Tags are found by name on first use (find(), again on each read until
// found, so tags registered later are picked up), the handles cached.
// readBits()/readRegisters() may run on several connections' threads at
// once: the handle cache is atomic, and the source must allow concurrent
// read()s (xTagTable over 32-bit copies does; PlcTagSource locks).
#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include "ModbusTcp.h"
#include "iTagSource.h"

namespace mbtcp {

enum class TagType : uint8_t { Bool, Int16, UInt16, Int32, UInt32, Float32 };

struct TagEntry {
    Table table;
    uint16_t address;
    TagType type;
    const char* tag;
    double scale;    // the tag's value is multiplied by this (not used for Bool)
};

class ModbusTagMap : public iModbusData {
public:
    static constexpr uint16_t kMaxEntries = 64;     // as the HMI's tag limit; 4 bytes of RAM each

    enum class Check : uint8_t {
        Ok,
        TooMany,        // more than kMaxEntries
        NoName,         // a null or empty tag name
        BadType,        // anything but Bool in Coils or DiscreteInputs
        BadScale,       // 0, NaN or infinite
        PastEnd,        // a two-register value at 65535
        Overlap,        // two entries share an address in one table
    };

    // entries must outlive the map. Nothing is checked here: call check().
    ModbusTagMap(idisplay::iTagSource& source, const TagEntry* entries, uint16_t count,
                 bool highWordFirst = true);

    // The table's sanity, before serving it. badIndex gets the first
    // offending entry (the later one of an overlapping pair).
    Check check(uint16_t* badIndex = nullptr) const;

    uint8_t readBits(Table table, uint16_t address, uint16_t count, uint8_t* out) override;
    uint8_t readRegisters(Table table, uint16_t address, uint16_t count, uint16_t* out) override;

    // Registers a type takes.
    static uint8_t width(TagType t) {
        return (t == TagType::Int32 || t == TagType::UInt32 || t == TagType::Float32) ? 2 : 1;
    }

private:
    // The entry of table covering address, or -1.
    int32_t lookup(Table table, uint16_t address) const;
    // The tag's value; false if it can't be had.
    bool value(uint16_t index, idisplay::xTagValue& out);
    // An entry's registers (1 or 2, in wire order); an exception code.
    uint8_t encode(uint16_t index, uint16_t words[2]);

    idisplay::iTagSource& source_;
    const TagEntry* entries_;
    uint16_t count_;
    bool highWordFirst_;
    std::atomic<int32_t> handles_[kMaxEntries];   // -2 not looked up yet / not found
};

} // namespace mbtcp
