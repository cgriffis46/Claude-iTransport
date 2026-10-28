// Host test for Stm32HalSpiBlockTransport, the real file with its real
// interrupt callbacks, against a simulated HAL SPI (stub_hal_spi/) whose
// receive, as ST's does, transmits the receive buffer itself. The
// transport must still put 0x00 on MOSI while it reads: an ATWINC1500
// reads a byte there as the start of a new command (the owner's capture,
// 2026-10-28, with the byte just received going back out). Build as one
// line:
//
//   g++ -std=c++17 -Wall -Wextra -Istub_hal_spi -Istub -I../inc -I../hw/stm32/inc -I../hw/freertos/inc
//       stm32_spi_block_transport_test.cpp stub_hal_spi/fake_spi_hal.cpp
//       ../hw/stm32/src/Stm32HalSpiBlockTransport.cpp ../hw/stm32/src/Stm32SpiItCallbacks.cpp
//       ../src/BusTransport.cpp ../src/SpiBlockTransport.cpp ../src/SPITransport.cpp -o stm32_spi_block_transport_test
#include <cstdio>
#include <cstring>
#include <vector>
#include "Stm32HalSpiBlockTransport.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static bool allZero(const std::vector<uint8_t>& v) {
    for (uint8_t b : v) if (b != 0) return false;
    return !v.empty();
}

static int g_mutex;

int main() {
    SPI_TypeDef regs{};
    DMA_HandleTypeDef dmaTx{}, dmaRx{};
    SPI_HandleTypeDef hspi{&regs, nullptr, nullptr};
    GPIO_TypeDef csPort{};
    g_fakeSpi.chip = [](uint8_t mosi) { return static_cast<uint8_t>(mosi ^ 0xA5); };

    std::printf("a short read (interrupt): zeros on MOSI, whatever the buffer held\n");
    {
        g_fakeSpi.calls.clear();
        Stm32HalSpiBlockTransport spi(&hspi, &csPort, 4, &g_mutex);
        const uint8_t hdr[4] = {0xCA, 0x00, 0x10, 0x00};
        uint8_t buf[4];
        std::memset(buf, 0xCA, sizeof buf);   // the last byte read: the echo
        check(spi.beginRead(hdr, 4, buf, 4), "issued");
        fakeSpiIrq(&hspi);
        fakeSpiIrq(&hspi);
        check(!spi.isBusy() && !spi.lastOpFailed() && !g_fakeSpi.csLow, "landed, chip-select raised");
        check(g_fakeSpi.calls.size() == 2 && !g_fakeSpi.calls[0].rx &&
              g_fakeSpi.calls[0].mosi == std::vector<uint8_t>(hdr, hdr + 4), "the header goes out as it is");
        check(g_fakeSpi.calls.size() == 2 && g_fakeSpi.calls[1].rx && !g_fakeSpi.calls[1].dma &&
              g_fakeSpi.calls[1].csLow, "then a receive by interrupt, chip-select still low");
        check(g_fakeSpi.calls.size() == 2 && allZero(g_fakeSpi.calls[1].mosi), "0x00 on MOSI throughout the receive");
        check(buf[0] == 0xA5 && buf[3] == 0xA5, "and the chip's answer to those zeros in the buffer");
    }

    std::printf("a long read (DMA): the same\n");
    {
        g_fakeSpi.calls.clear();
        hspi.hdmatx = &dmaTx;
        hspi.hdmarx = &dmaRx;
        Stm32HalSpiBlockTransport spi(&hspi, &csPort, 4, &g_mutex);
        const uint8_t hdr[3] = {0x00, 0x39, 0x00};
        static uint8_t buf[1400];
        std::memset(buf, 0xF3, sizeof buf);
        check(spi.beginRead(hdr, 3, buf, sizeof buf), "issued");
        fakeSpiIrq(&hspi);
        fakeSpiIrq(&hspi);
        check(!spi.isBusy() && !spi.lastOpFailed(), "landed");
        check(g_fakeSpi.calls.size() == 2 && g_fakeSpi.calls[1].rx && g_fakeSpi.calls[1].dma &&
              g_fakeSpi.calls[1].mosi.size() == sizeof buf, "a receive by DMA, 1400 bytes");
        check(g_fakeSpi.calls.size() == 2 && allZero(g_fakeSpi.calls[1].mosi), "0x00 on MOSI throughout");
        check(buf[0] == 0xA5 && buf[sizeof buf - 1] == 0xA5, "the answer in the buffer");
        hspi.hdmatx = nullptr;
        hspi.hdmarx = nullptr;
    }

    std::printf("a write: the data goes out unchanged\n");
    {
        g_fakeSpi.calls.clear();
        Stm32HalSpiBlockTransport spi(&hspi, &csPort, 4, &g_mutex);
        const uint8_t hdr[1] = {0xC9};
        uint8_t data[5] = {0x00, 0xE8, 0x24, 0x00, 0x52};
        check(spi.beginWrite(hdr, 1, data, 5), "issued");
        fakeSpiIrq(&hspi);
        fakeSpiIrq(&hspi);
        check(!spi.isBusy() && !spi.lastOpFailed(), "landed");
        check(g_fakeSpi.calls.size() == 2 && !g_fakeSpi.calls[1].rx &&
              g_fakeSpi.calls[1].mosi == std::vector<uint8_t>(data, data + 5), "header, then the data as given");
    }

    std::printf(g_failures ? "FAILED\n" : "all passed\n");
    return g_failures ? 1 : 0;
}
