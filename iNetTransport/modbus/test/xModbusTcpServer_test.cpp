// Host test for xModbusTcpServer over the operating system's sockets
// (SocketNetDevice on itransport's linux_rtos), backed by iDisplay's
// xTagTable as the B-L475E-IOT01A bring-up's tags are:
//   - a raw socket client: exact bytes, pipelined requests, a request split
//     byte by byte, a write refused, a bad frame closing the connection,
//     the idle timeout, reconnecting, stop();
//   - pymodbus (an independent implementation) reading the same map, when
//     python3 can import it (else those checks are skipped, and said so).
// Built by iNetTransport's CMake as xModbusTcpServer_test_linux.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include "NetSockets.h"
#include "SocketNetDevice.h"
#include "xEthernet.h"
#include "ModbusTagMap.h"
#include "xModbusTcpServer.h"
#include "xTagTable.h"

using namespace std::chrono;

static int g_failures = 0;
static int g_checks = 0;
static void check(bool ok, const char* what) {
    ++g_checks;
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
static bool has(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

static std::string run(const std::string& cmd, int* status = nullptr) {
    std::string out;
    FILE* p = popen(cmd.c_str(), "r");
    if (!p) return out;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, p)) > 0) out.append(buf, n);
    const int st = pclose(p);
    if (status) *status = st;
    return out;
}

static uint16_t freePort() {
    const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a);
    socklen_t len = sizeof a;
    ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &len);
    ::close(fd);
    return ntohs(a.sin_port);
}

// A plain blocking client socket with a receive timeout.
struct Raw {
    int fd = -1;
    bool connect(uint16_t port) {
        for (int i = 0; i < 50; ++i) {   // the server may still be getting to listen()
            fd = ::socket(AF_INET, SOCK_STREAM, 0);
            timeval tv{2, 0};
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            sockaddr_in a{};
            a.sin_family = AF_INET;
            a.sin_port = htons(port);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::connect(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) return true;
            ::close(fd);
            fd = -1;
            std::this_thread::sleep_for(milliseconds(50));
        }
        return false;
    }
    void send(const std::vector<uint8_t>& b) { ::send(fd, b.data(), b.size(), MSG_NOSIGNAL); }
    // Exactly n bytes, or fewer if the peer closed or 2 s passed.
    std::vector<uint8_t> recv(size_t n) {
        std::vector<uint8_t> b(n);
        size_t got = 0;
        while (got < n) {
            const ssize_t r = ::recv(fd, b.data() + got, n - got, 0);
            if (r <= 0) break;
            got += static_cast<size_t>(r);
        }
        b.resize(got);
        return b;
    }
    // The peer closed: recv() sees 0 (not a timeout).
    bool closedByPeer(int waitMs) {
        timeval tv{waitMs / 1000, (waitMs % 1000) * 1000};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        uint8_t b;
        return ::recv(fd, &b, 1, 0) == 0;
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
    ~Raw() { close(); }
};

typedef std::vector<uint8_t> Bytes;
static Bytes readReq(uint8_t fc, uint16_t addr, uint16_t qty, uint16_t tid) {
    return {static_cast<uint8_t>(tid >> 8), static_cast<uint8_t>(tid), 0, 0, 0, 6, 1, fc,
            static_cast<uint8_t>(addr >> 8), static_cast<uint8_t>(addr),
            static_cast<uint8_t>(qty >> 8), static_cast<uint8_t>(qty)};
}

// ---- the tags: the application's variables, as on the L475 ----
static float g_tc = 21.5f;
static float g_rh = 45.67f;
static uint16_t g_count = 65535;
static int32_t g_big = -100000;
static uint32_t g_ubig = 3000000000u;
static bool g_run = true, g_alarm = false, g_door = true;
static double g_level = 3.5;
static int16_t g_sp = -5;
static const idisplay::xTagTable::Entry kTags[] = {
    idisplay::xTagTable::var("t_c", g_tc),       idisplay::xTagTable::var("rh", g_rh),
    idisplay::xTagTable::var("count", g_count),  idisplay::xTagTable::var("big", g_big),
    idisplay::xTagTable::var("ubig", g_ubig),    idisplay::xTagTable::var("run", g_run),
    idisplay::xTagTable::var("alarm", g_alarm),  idisplay::xTagTable::var("level", g_level),
    idisplay::xTagTable::var("door", g_door),    idisplay::xTagTable::var("sp", g_sp, true),
};

static const mbtcp::TagEntry kMap[] = {
    {mbtcp::Table::Coils,            0, mbtcp::TagType::Bool,    "run",   1},
    {mbtcp::Table::Coils,            1, mbtcp::TagType::Bool,    "alarm", 1},
    {mbtcp::Table::Coils,            2, mbtcp::TagType::Bool,    "level", 1},
    {mbtcp::Table::DiscreteInputs,  10, mbtcp::TagType::Bool,    "door",  1},
    {mbtcp::Table::InputRegisters,   0, mbtcp::TagType::Float32, "t_c",   1},
    {mbtcp::Table::InputRegisters,   2, mbtcp::TagType::Int16,   "rh",    10},
    {mbtcp::Table::InputRegisters,   3, mbtcp::TagType::UInt16,  "count", 1},
    {mbtcp::Table::InputRegisters,   4, mbtcp::TagType::Int32,   "big",   1},
    {mbtcp::Table::InputRegisters,   6, mbtcp::TagType::UInt32,  "ubig",  1},
    {mbtcp::Table::InputRegisters,   8, mbtcp::TagType::Bool,    "run",   1},
    {mbtcp::Table::HoldingRegisters, 100, mbtcp::TagType::Int16, "sp",    1},
};

int main() {
    SocketNetDevice dev;
    xNetInterface::Config ncfg;
    ncfg.maxSockets = 4;
    ncfg.ntpIntervalMs = 0;
    xEthernet eth(dev, ncfg);
    NetConfig net;
    net.mac = MacAddress(0x02, 0, 0, 0, 0, 2);
    net.ip = IpAddress(127, 0, 0, 1);
    net.subnet = IpAddress(255, 0, 0, 0);
    eth.begin(net);
    std::atomic<bool> quit{false};
    std::thread driver([&] { while (!quit) eth.service(20); });
    check(eth.waitAddress(2000), "the interface has its address");

    idisplay::xTagTable tags(kTags, sizeof kTags / sizeof kTags[0]);
    mbtcp::ModbusTagMap map(tags, kMap, sizeof kMap / sizeof kMap[0]);
    check(map.check() == mbtcp::ModbusTagMap::Check::Ok, "the map checks out");

    const uint16_t port = freePort();
    xModbusTcpServer::Config cfg;
    cfg.port = port;
    cfg.idleTimeoutMs = 1500;
    xModbusTcpServer server(eth, map, cfg);
    std::thread srv([&] { server.run(); });

    std::printf("raw client\n");
    {
        Raw c;
        check(c.connect(port), "connects");
        c.send(readReq(4, 0, 2, 0x0101));
        Bytes r = c.recv(13);
        check(r == Bytes({0x01, 0x01, 0, 0, 0, 7, 1, 4, 4, 0x41, 0xAC, 0x00, 0x00}),
              "input registers 0..1: 21.5 as 41 AC 00 00, header echoed");

        // Two requests in one send: both answered, in order.
        Bytes two = readReq(3, 100, 1, 0x0202);
        const Bytes b = readReq(1, 0, 3, 0x0303);
        two.insert(two.end(), b.begin(), b.end());
        c.send(two);
        r = c.recv(11 + 10);
        check(r.size() == 21 && r[0] == 2 && r[1] == 2 && r[9] == 0xFF && r[10] == 0xFB,
              "pipelined: holding 100 = -5 first");
        check(r.size() == 21 && r[11] == 3 && r[12] == 3 && r[18] == 1 && r[19] == 1 && r[20] == 0x05,
              "pipelined: then coils 0..2 = 101");

        // One request a byte at a time.
        const Bytes one = readReq(2, 10, 1, 0x0404);
        for (uint8_t x : one) {
            c.send(Bytes{x});
            std::this_thread::sleep_for(milliseconds(5));
        }
        r = c.recv(10);
        check(r == Bytes({4, 4, 0, 0, 0, 4, 1, 2, 1, 1}), "a request sent byte by byte: discrete input 10 on");

        // A write: refused, and the connection carries on.
        c.send({0, 5, 0, 0, 0, 6, 1, 0x06, 0, 100, 0, 7});
        r = c.recv(9);
        check(r == Bytes({0, 5, 0, 0, 0, 3, 1, 0x86, 0x01}), "write single register: exception 01");
        check(g_sp == -5, "the variable is untouched");
        c.send(readReq(3, 100, 1, 6));
        r = c.recv(11);
        check(r.size() == 11, "still answering after the exception");

        // Values change: the next read follows.
        g_tc = -3.25f;
        c.send(readReq(4, 0, 2, 7));
        r = c.recv(13);
        check(r.size() == 13 && r[9] == 0xC0 && r[10] == 0x50 && r[11] == 0 && r[12] == 0, "21.5 -> -3.25 (C0 50 00 00)");
        g_tc = 21.5f;

        // Not Modbus TCP: protocol id 1 closes the connection.
        Bytes bad = readReq(3, 100, 1, 8);
        bad[3] = 1;
        c.send(bad);
        check(c.closedByPeer(2000), "protocol id 1: the server closes the connection");
    }
    std::this_thread::sleep_for(milliseconds(300));
    check(server.stats().badFrames == 1, "counted in badFrames");

    std::printf("idle timeout\n");
    {
        Raw c;
        check(c.connect(port), "connects again (the server listened again)");
        const auto t0 = steady_clock::now();
        const bool closed = c.closedByPeer(4000);
        const long ms = static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
        check(closed && ms >= 1300 && ms < 3500, "silent: closed after about idleTimeoutMs (1.5 s)");
    }
    std::this_thread::sleep_for(milliseconds(300));
    check(server.stats().timeouts == 1, "counted in timeouts");
    {
        // Asking every 0.5 s for 3 s (twice idleTimeoutMs): never timed out.
        Raw c;
        check(c.connect(port), "connects again");
        bool all = true;
        for (int i = 0; i < 6; ++i) {
            c.send(readReq(3, 100, 1, static_cast<uint16_t>(0x0900 + i)));
            all = all && c.recv(11).size() == 11;
            std::this_thread::sleep_for(milliseconds(500));
        }
        check(all, "a client asking every 0.5 s is answered for 3 s (each request restarts the idle time)");
    }
    std::this_thread::sleep_for(milliseconds(300));
    check(server.stats().timeouts == 1, "and not counted as a timeout");

    std::printf("pymodbus\n");
    int st = -1;
    run("python3 -c 'import pymodbus' 2>/dev/null", &st);
    if (st != 0) {
        std::printf("  skip  pymodbus not installed (pip install pymodbus)\n");
    } else {
        const std::string out = run(std::string("python3 ") + MODBUS_TEST_DIR "/modbus_client.py " +
                                    std::to_string(port) + " 2>&1");
        check(has(out, "connect ok"), "pymodbus connects");
        check(has(out, "t_c 21.500"), "Float32 21.5 as pymodbus decodes it (big word order)");
        check(has(out, "rh_x10 457"), "Int16 45.67 x 10 -> 457");
        check(has(out, "count 65535"), "UInt16 65535");
        check(has(out, "big -100000"), "Int32 -100000");
        check(has(out, "ubig 3000000000"), "UInt32 3000000000");
        check(has(out, "run_reg 1"), "a Bool in a register: 1");
        check(has(out, "coils 101"), "coils 0..2: on off on");
        check(has(out, "door 1"), "discrete input 10: on");
        check(has(out, "sp -5"), "holding 100: -5");
        check(has(out, "write_ex 1"), "write_register: exception 01");
        check(has(out, "gap_ex 2"), "an unmapped register: exception 02");
        check(has(out, "qty_ex 3") || has(out, "qty_ex client-refused"), "126 registers: 03 (or refused by pymodbus)");
        check(has(out, "after ok"), "the connection still answers after exceptions");
        check(g_sp == -5, "nothing was written");
        if (g_failures) std::printf("%s", out.c_str());
    }

    std::printf("stop\n");
    server.stop();
    const auto t0 = steady_clock::now();
    srv.join();
    const long ms = static_cast<long>(duration_cast<milliseconds>(steady_clock::now() - t0).count());
    check(ms < 2500, "run() returns soon after stop()");
    const xModbusTcpServer::Stats s = server.stats();
    std::printf("  stats: accepted %u requests %u exceptions %u badFrames %u timeouts %u\n",
                (unsigned)s.accepted, (unsigned)s.requests, (unsigned)s.exceptions, (unsigned)s.badFrames,
                (unsigned)s.timeouts);
    check(s.accepted >= 3 && s.requests >= 8 && s.exceptions >= 1 && !s.connected, "stats add up");

    quit = true;
    driver.join();
    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
