#pragma once
// A 1-Wire line with one DS18B20 on it, as a UART wired to the line hears
// it (Maxim application note 214): each character sent is one slot, and
// what comes back is the character as the line carried it. Hooked onto a
// simulated ESP-IDF UART port (sim/driver/uart.h's `line`), it answers
// EspIdfOneWireTransport the way the real line would:
//
//   reset (9600 baud, 0xF0)   a device answering pulls the line low in the
//                             high half: heard 0xE0. Nobody: 0xF0.
//                             A shorted line: 0x00.
//   slot (115200 baud)        0xFF (write 1, or read) and 0x00 (write 0)
//                             come back as sent, except a read slot where
//                             the device sends 0: heard 0xFE.
//
// The device takes Skip ROM (CC), Convert T (44) and Read Scratchpad (BE),
// bytes least significant bit first, and sends the 9 byte scratchpad with
// its CRC. Timing (750 ms conversions) is left to the driver; a conversion
// here finishes at once. From the DS18B20 datasheet's command set and
// Maxim's CRC-8 (general knowledge), as isensor's DS18B20_test models it.
#include <cstddef>
#include <cstdint>
#include "driver/uart.h"

struct SimOneWireLine {
    bool    present = true;
    bool    shorted = false;
    int     dropEcho = 0;          // this many operations lose their last character
    int16_t ambient = 0x0191;      // what a conversion measures: 25.0625 C
    uint8_t config = 0x7F;         // 12 bit

    int16_t latched = 0x0550;      // the scratchpad's temperature: 85 C at power up
    enum State { Idle, Rom, Function, Sending } state = Idle;
    uint8_t inByte = 0, inBits = 0;
    uint8_t pad[9] = {0};
    int     sendBit = 0;
    int     resets = 0, conversions = 0, reads = 0;
    int     unknownCommands = 0;

    static uint8_t crc8(const uint8_t* p, int n) {
        uint8_t crc = 0;
        for (int i = 0; i < n; ++i) {
            uint8_t b = p[i];
            for (int k = 0; k < 8; ++k) {
                const uint8_t mix = (crc ^ b) & 0x01;
                crc >>= 1;
                if (mix) crc ^= 0x8C;
                b >>= 1;
            }
        }
        return crc;
    }

    void byteIn(uint8_t b) {
        if (state == Rom) {
            if (b == 0xCC) state = Function; else { ++unknownCommands; state = Idle; }
        } else if (state == Function) {
            if (b == 0x44) {
                latched = ambient;
                ++conversions;
                state = Idle;
            } else if (b == 0xBE) {
                pad[0] = static_cast<uint8_t>(latched & 0xFF);
                pad[1] = static_cast<uint8_t>((latched >> 8) & 0xFF);
                pad[2] = 0x4B; pad[3] = 0x46;          // alarm registers, power-up values
                pad[4] = config;
                pad[5] = 0xFF; pad[6] = 0x0C; pad[7] = 0x10;
                pad[8] = crc8(pad, 8);
                sendBit = 0;
                ++reads;
                state = Sending;
            } else { ++unknownCommands; state = Idle; }
        }
    }

    uint8_t slot(uint8_t tx, int baud) {
        if (shorted) return 0x00;
        if (baud < 20000) {                                // a reset pulse
            ++resets;
            state = present ? Rom : Idle;
            inByte = 0; inBits = 0;
            return present ? 0xE0 : tx;
        }
        if (state == Sending) {
            const int bit = (pad[sendBit / 8] >> (sendBit % 8)) & 1;
            if (++sendBit >= 72) state = Idle;
            return (tx == 0xFF && bit == 0) ? 0xFE : tx;
        }
        if (state == Rom || state == Function) {
            inByte |= static_cast<uint8_t>((tx == 0xFF ? 1u : 0u) << inBits);
            if (++inBits == 8) {
                const uint8_t b = inByte;
                inByte = 0; inBits = 0;
                byteIn(b);
            }
        }
        return tx;
    }

    // sim/driver/uart.h's line hook.
    static void onWrite(SimUartPort& p, const uint8_t* tx, size_t n, void* ctx) {
        SimOneWireLine& l = *static_cast<SimOneWireLine*>(ctx);
        size_t heard = n;
        if (l.dropEcho > 0) { --l.dropEcho; heard = n ? n - 1 : 0; }
        for (size_t i = 0; i < n; ++i) {
            const uint8_t c = l.slot(tx[i], p.baud);
            if (i < heard) p.rxData.push_back(c);
        }
    }
    void attach(SimUartPort& p) { p.line = &SimOneWireLine::onWrite; p.lineCtx = this; }
};
