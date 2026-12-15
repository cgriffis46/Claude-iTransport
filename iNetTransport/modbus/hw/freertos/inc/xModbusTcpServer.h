#pragma once
// A Modbus TCP server connection on an xEthernet or xWifi: listens on the
// port, serves one client at a time with mbtcp::handleAdu(), and listens
// again when it leaves. Reads only (see ModbusTcp.h).
//
//     static mbtcp::ModbusTagMap map(tags, kMap, kMapCount);
//     static xModbusTcpServer modbus(wifi, map, xModbusTcpServer::Config());
//     osThreadNew([](void* m) { static_cast<xModbusTcpServer*>(m)->run(); }, &modbus, &attrs);
//
// Each instance is one connection slot with its own socket and thread, and
// nothing is allocated: for two clients at once, make two servers on the
// same port and run each in its own thread (as xClient listens: several
// clients may listen on one port). On the ISM43362 there are three sockets
// for everything, so one is the usual number.
//
// Requests are answered in order; several in one read (pipelined) are each
// answered. A frame that isn't Modbus TCP (protocol id not 0, a length
// outside 2..254) closes the connection, as nothing after it can be framed.
// A client silent for idleTimeoutMs is closed (counted in timeouts).
//
// The thread's stack: serve() 584 bytes (the 260 byte request and response
// buffers), handleAdu() 320 (the register array), ModbusTagMap about 120
// (-fstack-usage, Cortex-M4F gnu++14 -Os; the chain added up by hand), plus
// the tag source's read() and xClient's. Give it 1.5 KB. 56 bytes an
// instance; 2.6 KB of code with the codec and the map.
#include <atomic>
#include <stdint.h>
#include "ModbusTcp.h"
#include "xClient.h"
#include "xNetInterface.h"

class xModbusTcpServer {
public:
    struct Config {
        uint16_t port = 502;
        uint32_t idleTimeoutMs = 60000;   // no request for this long: closed
        uint32_t writeTimeoutMs = 2000;   // a response that can't be queued in this time: closed
    };

    struct Stats {
        uint32_t accepted;      // connections
        uint32_t requests;      // ADUs answered
        uint32_t exceptions;    // of those, with an exception (writes refused included)
        uint32_t badFrames;     // connections closed for a frame that isn't Modbus TCP
        uint32_t timeouts;      // connections closed for idling
        uint32_t listenEnded;   // listens the interface ended with no connection (a lost link)
        bool     connected;     // a client now
    };

    xModbusTcpServer(xNetInterface& net, mbtcp::iModbusData& data, const Config& cfg);

    xModbusTcpServer(const xModbusTcpServer&) = delete;
    xModbusTcpServer& operator=(const xModbusTcpServer&) = delete;

    // The thread's body. Returns after stop(), within about a second.
    void run();

    // Asks run() to close its connection or listen and return.
    void stop() { stopping_.store(true); }

    Stats stats() const;

private:
    void serve();

    xNetInterface& net_;
    mbtcp::iModbusData& data_;
    Config cfg_;
    xClient sock_;
    std::atomic<bool> stopping_{false};
    std::atomic<bool> connected_{false};
    std::atomic<uint32_t> accepted_{0}, requests_{0}, exceptions_{0}, badFrames_{0}, timeouts_{0},
        listenEnded_{0};
};
