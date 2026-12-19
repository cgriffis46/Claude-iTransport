// Host test for I2cBlockTransport — an iBlockTransport over I2C with a
// 16- or 8-bit index (the VL53L7CX's) — on its own (BusTransport's
// polling defaults) and under FreeRtosTransport, against the simulated
// RTOS in stub/cmsis_os2.h. Build as one line:
//
//   g++ -std=c++17 -Wall -Wextra -I../inc -I../hw/freertos/inc -Istub i2c_block_transport_test.cpp
//       ../src/BusTransport.cpp ../src/I2cBlockTransport.cpp -o i2c_block_transport_test
#include <cstdio>
#include <cstring>
#include <vector>
#include "I2cBlockTransport.h"
#include "FreeRtosTransport.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static int g_i2c1, g_i2c2;   // stand in for &hi2c1, &hi2c2
static int g_mtxI2c1;        // an osMutexNew() result
static int g_taskA;

// Records each hardware call. Nothing completes until the test fires
// the interrupt with irq(), as on the real thing.
template <typename TBase>
class Fake : public TBase {
public:
    Fake(void* bus, void* mutex) : TBase(bus, 0x29, mutex), bus_(bus) {}

    enum Kind { Mem, Tx, Rx };
    struct Call { Kind kind; uint16_t index; uint8_t indexLen; uint8_t* ptr; uint16_t len; uint8_t addr; };
    std::vector<Call> calls;
    int  refuseCall = -1;          // index of the hal*() call to refuse
    uint8_t fill = 0x5C;           // what a receive reads

    void irq(bool failed = false) { BusTransport::onTransferComplete(bus_, failed); }
    std::vector<uint8_t> sent(size_t i) const { return {calls[i].ptr, calls[i].ptr + calls[i].len}; }

protected:
    bool halMemWrite(uint16_t index, uint8_t indexLen, uint8_t* p, uint16_t n) override { return note({Mem, index, indexLen, p, n, this->devAddr8bit_}); }
    bool halMasterTransmit(uint8_t* p, uint16_t n) override { return note({Tx, 0, 0, p, n, this->devAddr8bit_}); }
    bool halMasterReceive(uint8_t* p, uint16_t n) override {
        if (!note({Rx, 0, 0, p, n, this->devAddr8bit_})) return false;
        std::memset(p, fill, n);
        return true;
    }

private:
    bool note(Call c) {
        if (static_cast<int>(calls.size()) == refuseCall) { calls.push_back({c.kind, 0, 0, nullptr, 0, 0}); return false; }
        calls.push_back(c);
        return true;
    }
    void* bus_;
};

using PlainBlock = Fake<I2cBlockTransport>;
using RtosBlock  = Fake<FreeRtosTransport<I2cBlockTransport>>;

static const uint8_t kIdx[2] = {0x7F, 0xFF};   // the VL53L7CX's page register

int main() {
    std::printf("write: one memory write, the 16-bit index MSB first, the data from the caller's buffer\n");
    {
        PlainBlock i2c(&g_i2c1, nullptr);
        static const uint8_t fw[4096] = {1, 2, 3};
        check(i2c.beginWrite(kIdx, 2, fw, sizeof fw), "a 4 KB write is issued (no 32-byte limit)");
        check(i2c.calls.size() == 1 && i2c.calls[0].kind == PlainBlock::Mem && i2c.calls[0].index == 0x7FFF
              && i2c.calls[0].indexLen == 2 && i2c.calls[0].ptr == fw && i2c.calls[0].len == 4096,
              "HAL memory write: index 0x7FFF, 16-bit, straight from the buffer");
        check(i2c.calls[0].addr == 0x52, "7-bit 0x29 sent as 0x52 (the datasheet's)");
        check(i2c.isBusy(), "busy until the interrupt");
        i2c.irq();
        check(!i2c.isBusy() && !i2c.lastOpFailed(), "one interrupt finishes it");

        const uint8_t one[1] = {0x42};
        uint8_t v = 7;
        check(i2c.beginWrite(one, 1, &v, 1) && i2c.calls[1].indexLen == 1 && i2c.calls[1].index == 0x42, "an 8-bit index");
        i2c.irq();
        check(!i2c.isBusy(), "lands");
    }

    std::printf("read: the index, a STOP, then the data received into the caller's buffer\n");
    {
        PlainBlock i2c(&g_i2c1, nullptr);
        uint8_t buf[3000] = {0};
        check(i2c.beginRead(kIdx, 2, buf, sizeof buf), "issued");
        check(i2c.calls.size() == 1 && i2c.calls[0].kind == PlainBlock::Tx && i2c.sent(0) == std::vector<uint8_t>(kIdx, kIdx + 2),
              "the index goes out alone first");
        check(i2c.isBusy(), "busy while the index is in flight");
        i2c.irq();
        check(i2c.calls.size() == 2 && i2c.calls[1].kind == PlainBlock::Rx && i2c.calls[1].ptr == buf && i2c.calls[1].len == 3000,
              "its interrupt starts the receive, into the caller's buffer");
        check(i2c.isBusy(), "still busy between the parts");
        i2c.irq();
        check(!i2c.isBusy() && !i2c.lastOpFailed() && buf[0] == 0x5C && buf[2999] == 0x5C, "landed");
    }

    std::printf("failures and limits\n");
    {
        PlainBlock i2c(&g_i2c1, nullptr);
        uint8_t buf[4] = {0};
        i2c.beginRead(kIdx, 2, buf, 4);
        i2c.irq(/*failed=*/true);
        check(i2c.calls.size() == 1, "an index not acknowledged is not followed by a read");
        check(!i2c.isBusy() && i2c.lastOpFailed(), "transfer over, failed");

        i2c.calls.clear();
        i2c.refuseCall = 1;  // the read won't start
        i2c.beginRead(kIdx, 2, buf, 4);
        i2c.irq();
        check(!i2c.isBusy() && i2c.lastOpFailed(), "a read that fails to start ends the transfer, failed");

        i2c.calls.clear();
        i2c.refuseCall = 0;  // the index won't start
        check(!i2c.beginRead(kIdx, 2, buf, 4), "refused index: not issued");
        check(!i2c.isBusy(), "and nothing left in flight");
        i2c.calls.clear();
        check(!i2c.beginWrite(kIdx, 2, buf, 4), "refused memory write: not issued");
        i2c.refuseCall = -1;
        check(!i2c.isBusy(), "nothing in flight");

        i2c.calls.clear();
        check(i2c.beginWrite(kIdx, 2, nullptr, 0), "index only (len 0) is allowed");
        check(i2c.calls.size() == 1 && i2c.calls[0].kind == PlainBlock::Tx && i2c.sent(0) == std::vector<uint8_t>(kIdx, kIdx + 2),
              "and is a plain transmit of the index");
        i2c.irq();
        check(!i2c.isBusy() && !i2c.lastOpFailed(), "one part");

        i2c.calls.clear();
        check(i2c.beginRead(nullptr, 0, buf, 4) && i2c.calls.size() == 1 && i2c.calls[0].kind == PlainBlock::Rx, "no index: straight to the read");
        i2c.irq();
        check(!i2c.isBusy(), "one part");
        i2c.calls.clear();
        check(i2c.beginWrite(nullptr, 0, buf, 4) && i2c.calls[0].kind == PlainBlock::Tx && i2c.calls[0].ptr == buf, "no index: the data alone");
        i2c.irq();

        const uint8_t three[3] = {0, 0, 0};
        check(!i2c.beginWrite(three, 3, buf, 1) && !i2c.beginRead(three, 3, buf, 1), "an index over 2 bytes refused");
        check(!i2c.beginRead(kIdx, 2, buf, 0), "a read of nothing refused");
        check(!i2c.beginWrite(nullptr, 0, nullptr, 0), "nothing at all refused");
        check(!i2c.beginRead(kIdx, 2, nullptr, 4), "null data with a length refused");
        check(!i2c.beginWrite(kIdx, 2, buf, 0x10000), "over kMaxDataLen refused");
        check(!i2c.isBusy(), "none of them left anything in flight");
    }

    std::printf("FreeRtosTransport<I2cBlockTransport>: one wake-up per transfer, not per part\n");
    {
        RtosBlock i2c(&g_i2c2, &g_mtxI2c1);
        g_rtos.current = &g_taskA;
        g_rtos.sets = 0;
        uint8_t buf[512] = {0};
        check(i2c.beginRead(kIdx, 2, buf, sizeof buf), "issued");
        check(g_rtos.owner[&g_mtxI2c1] == &g_taskA, "bus mutex held by the issuing thread");
        i2c.irq();
        check(g_rtos.sets == 0, "the index's interrupt wakes nobody");
        g_rtos.whileBlocked = [&] { i2c.irq(); };
        check(!i2c.isBusy(), "thread sleeps in isBusy() and is woken by the read's interrupt");
        check(g_rtos.sets == 1 && g_rtos.owner[&g_mtxI2c1] == nullptr, "woken once; mutex released");
        g_rtos.whileBlocked = nullptr;
    }

    std::printf("%s (%d failure%s)\n", g_failures ? "FAILED" : "PASSED", g_failures, g_failures == 1 ? "" : "s");
    return g_failures ? 1 : 0;
}
