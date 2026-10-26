// Host test for xBNO085's byte path and SHTP frame assembly, against a
// single threaded FreeRTOS stand-in (test/stub/): bytes in through the
// transport's sink, frames out of the queue. Build as one line:
//
//   g++ -std=c++17 -Wall -Wextra -I../inc -Istub -I../../../iTransport/itransport/inc
//       xbno085_test.cpp ../src/xBNO085.cpp -o xbno085_test
#include <cstdio>
#include <cstring>
#include <vector>
#include "xBNO085.h"

static int g_checks = 0, g_failures = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failures; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

// A UART as the driver sees it: what it writes is kept, received bytes
// are handed to the sink one at a time (the "interrupt").
struct FakeUart : iTransport {
    iTransportRxSink* sink = nullptr;
    std::vector<uint8_t> written;
    bool write(const uint8_t* data, size_t len) override {
        written.insert(written.end(), data, data + len);
        return true;
    }
    void setRxSink(iTransportRxSink& s) override { sink = &s; }
    void receive(const std::vector<uint8_t>& bytes) { for (uint8_t b : bytes) sink->onByteReceived(b); }
};

static std::vector<uint8_t> frame(const ShtpFrame& f) { return std::vector<uint8_t>(f.data, f.data + f.length); }

// Runs the framer until the stream buffer is empty.
static void drain(xBNO085& d) { while (d.processAvailableBytes(0) > 0) {} }

int main() {
    // The constructor attaches itself to the transport; bytes arriving
    // ask for a context switch (the framer task is waiting on them).
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 4);
        CHECK(uart.sink == &d);
        CHECK(stubrtos::liveObjects() == 2);
        uart.receive({0x7E});
        CHECK(stubrtos::yields() == 1);
        CHECK(d.write(reinterpret_cast<const uint8_t*>("\x7E\x01"), 2) && uart.written.size() == 2);
    }
    CHECK(stubrtos::liveObjects() == 0);   // stream buffer and queue deleted

    // One frame between delimiters, then a second sharing the first's
    // closing 0x7E as its opening one.
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 4);
        uart.receive({0x7E, 0x01, 0x02, 0x03, 0x7E, 0x0A, 0x0B, 0x7E});
        drain(d);
        ShtpFrame f;
        CHECK(d.dequeueFrame(f, 0) && frame(f) == std::vector<uint8_t>({0x01, 0x02, 0x03}));
        CHECK(d.dequeueFrame(f, 0) && frame(f) == std::vector<uint8_t>({0x0A, 0x0B}));
        CHECK(!d.dequeueFrame(f, 0));
    }

    // Byte stuffing: 0x7D escapes the next byte (XOR 0x20), so 7D 5E is
    // a data 0x7E and 7D 5D a data 0x7D. Empty frames (7E 7E) give nothing.
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 4);
        uart.receive({0x7E, 0x7E, 0x11, 0x7D, 0x5E, 0x22, 0x7D, 0x5D, 0x33, 0x7E});
        drain(d);
        ShtpFrame f;
        CHECK(d.dequeueFrame(f, 0) && frame(f) == std::vector<uint8_t>({0x11, 0x7E, 0x22, 0x7D, 0x33}));
        CHECK(!d.dequeueFrame(f, 0));
    }

    // Bytes before the first 0x7E are noise; a frame cut by a burst
    // split over several reads still comes out whole.
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 4);
        uart.receive({0x55, 0x66, 0x7E, 0x01});
        drain(d);
        uart.receive({0x02, 0x7D});
        drain(d);
        uart.receive({0x5E, 0x7E});
        drain(d);
        ShtpFrame f;
        CHECK(d.dequeueFrame(f, 0) && frame(f) == std::vector<uint8_t>({0x01, 0x02, 0x7E}));
        CHECK(!d.dequeueFrame(f, 0));
    }

    // A frame longer than kMaxShtpFrameSize is dropped, not truncated,
    // and the next one after a 0x7E comes through.
    {
        FakeUart uart;
        xBNO085 d(uart, 1024, 4, 4);
        std::vector<uint8_t> in(1, 0x7E);
        in.insert(in.end(), ShtpFrame::kMaxShtpFrameSize + 1, 0x44);
        in.push_back(0x7E);
        uart.receive(in);
        drain(d);
        ShtpFrame f;
        CHECK(!d.dequeueFrame(f, 0));
        uart.receive({0x09, 0x7E});
        drain(d);
        CHECK(d.dequeueFrame(f, 0) && frame(f) == std::vector<uint8_t>({0x09}));
        // Exactly kMaxShtpFrameSize bytes fit.
        in.assign(ShtpFrame::kMaxShtpFrameSize, 0x45);
        in.push_back(0x7E);
        uart.receive(in);
        drain(d);
        CHECK(d.dequeueFrame(f, 0) && f.length == ShtpFrame::kMaxShtpFrameSize && f.data[0] == 0x45);
    }

    // The main thread falling behind: with the queue full, further
    // frames are dropped and the framer carries on.
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 2);
        uart.receive({0x7E, 1, 0x7E, 2, 0x7E, 3, 0x7E});
        drain(d);
        ShtpFrame f;
        CHECK(d.dequeueFrame(f, 0) && f.data[0] == 1);
        CHECK(d.dequeueFrame(f, 0) && f.data[0] == 2);
        CHECK(!d.dequeueFrame(f, 0));
        uart.receive({4, 0x7E});
        drain(d);
        CHECK(d.dequeueFrame(f, 0) && f.data[0] == 4);
    }

    // A full stream buffer drops the bytes that don't fit.
    {
        FakeUart uart;
        xBNO085 d(uart, 4, 1, 4);
        uart.receive({0x7E, 1, 2, 3, 4, 5});
        uint8_t buf[8];
        CHECK(d.readBytes(buf, sizeof buf, 0) == 4 && buf[3] == 3);
    }

    // The framer task is created with the stack and priority given.
    {
        FakeUart uart;
        xBNO085 d(uart, 64, 4, 4);
        CHECK(d.startFrameAssemblerTask(256, 3));
        CHECK(stubrtos::task().arg == &d && stubrtos::task().stack == 256 && stubrtos::task().prio == 3);
        CHECK(std::strcmp(stubrtos::task().name, "BNO085Framer") == 0);
    }

    std::printf("xbno085_test: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
