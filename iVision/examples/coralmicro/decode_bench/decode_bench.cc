// iVision's decode bench on the Coral Dev Board Micro (i.MX RT1176, its
// Cortex-M7, FreeRTOS, Coral's coralmicro SDK). No network: it answers one
// question before anything else is ported. Can ZXing-C++ on the M7, with
// the board's 324 x 324 camera, read the codes the Pi node reads, and how fast?
//
// 1. The bench: the iVision test images (copied to the board's filesystem
//    as /ivision/*.pgm by flashtool), each scaled and centred in a 324 x 324
//    frame, decoded by the same DecodeBench as `decode_bench_host` on a PC,
//    so the lines can be compared one for one. Twice: tryHarder on, then the
//    fast settings. Then a grey frame and noise (any read there is false).
// 2. Live: the camera streaming, every frame decoded, each read printed with
//    its time, and a summary every 5 s. The User button switches between
//    tryHarder and the fast settings. The green User LED is on while the
//    last frame had a code in it.
//
// Everything goes to the USB serial console (115200, the board's
// /dev/ttyACM0 or a COM port). See README.md for building and flashing.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <malloc.h>
#include <string>
#include <vector>

#include "DecodeBench.h"
#include "ImageScale.h"
#include "PnmImage.h"
#include "ZXingDecoder.h"
#include "zxing_exception_check.h"
#include "libs/base/filesystem.h"
#include "libs/base/gpio.h"
#include "libs/base/led.h"
#include "libs/base/timer.h"
#include "libs/camera/camera.h"
#include "third_party/freertos_kernel/include/FreeRTOS.h"
#include "third_party/freertos_kernel/include/task.h"

// The full libsupc++ (linked for its unwind tables, see CMakeLists.txt) sets
// std::terminate's handler to its verbose one, which names the exception's
// type through the C++ demangler: 32 KB of ITCM that overflowed it with Arm
// GCC 9-2020-q2. Defined here, the archive's copy and the demangler are never
// linked. It is only reached when an exception escapes everything, which
// CatchingDecoder is there to prevent.
namespace __gnu_cxx {
void __verbose_terminate_handler() {
    std::printf("terminate called: an exception escaped\r\n");
    std::abort();
}
}  // namespace __gnu_cxx

namespace {

using namespace vision;

constexpr uint16_t kFrame = coralmicro::CameraTask::kWidth;   // 324 (square sensor)
constexpr unsigned kRepeats = 5;
constexpr char     kDir[] = "/ivision";
constexpr uint32_t kSummaryMs = 5000;

// The bench's own task: ZXing's stack use isn't known here, so it gets a
// big one from the heap (SDRAM), filled with a pattern first so the use can
// be measured afterwards (this build has no uxTaskGetStackHighWaterMark).
constexpr size_t kStackWords = 16384;   // 64 KB
constexpr uint32_t kStackFill = 0xA5A5A5A5u;
StackType_t*       g_stack = nullptr;
StaticTask_t       g_tcb;

uint64_t boardMicros(void*) { return coralmicro::TimerMicros(); }

size_t stackUsedBytes() {
    size_t untouched = 0;   // the stack grows down from the top: count from the bottom
    while (untouched < kStackWords && g_stack[untouched] == kStackFill) ++untouched;
    return (kStackWords - untouched) * sizeof(StackType_t);
}

void printHeap(const char* when) {
    const struct mallinfo mi = mallinfo();
    std::printf("heap %s: %lu bytes in use, %lu claimed from the system\r\n", when,
                static_cast<unsigned long>(mi.uordblks), static_cast<unsigned long>(mi.arena));
}

// ZXing-C++ throws and catches its own exceptions while it decodes (QR's bit
// stream, for one), so it and this file are built with -fexceptions. One
// that escapes (a bad_alloc, a bug) is counted here instead of ending the
// program in std::terminate().
class CatchingDecoder : public iBarcodeDecoder {
public:
    explicit CatchingDecoder(iBarcodeDecoder& inner) : inner_(inner) {}
    size_t decode(const GrayImage& img, BarcodeRead* out, size_t max) override {
        try {
            return inner_.decode(img, out, max);
        } catch (...) {
            ++escaped_;
            return 0;
        }
    }
    uint32_t escaped() const { return escaped_; }

private:
    iBarcodeDecoder& inner_;
    uint32_t         escaped_ = 0;
};

ZXingDecoder::Config fastConfig() {
    ZXingDecoder::Config c;
    c.tryHarder = false;
    c.tryRotate = false;
    c.tryDownscale = false;
    return c;
}

struct BenchImage {
    std::string name;
    std::string expectedText;   // owned copy: BenchExpect points into it
    BenchExpect expect;
    PnmImage    img;
};

bool loadImages(std::vector<BenchImage>& out) {
    std::string list;
    const std::string listPath = std::string(kDir) + "/expected.txt";
    if (!coralmicro::LfsReadFile(listPath.c_str(), &list)) {
        std::printf("can't read %s: was the bench flashed with its data files?\r\n", listPath.c_str());
        return false;
    }
    size_t pos = 0;
    while (pos < list.size()) {
        size_t end = list.find('\n', pos);
        if (end == std::string::npos) end = list.size();
        std::vector<char> line(list.begin() + pos, list.begin() + end);
        line.push_back('\0');
        pos = end + 1;
        const char* file = nullptr;
        BenchExpect e;
        if (!DecodeBench::parseExpectLine(line.data(), &file, &e)) continue;
        std::string name = file;
        if (name.size() < 4 || (name.compare(name.size() - 4, 4, ".pgm") != 0 &&
                                name.compare(name.size() - 4, 4, ".ppm") != 0)) {
            continue;   // the JPEG scenes stay on the PC
        }
        std::vector<uint8_t> bytes;
        const std::string    path = std::string(kDir) + "/" + name;
        if (!coralmicro::LfsReadFile(path.c_str(), &bytes)) {
            std::printf("can't read %s\r\n", path.c_str());
            return false;
        }
        out.emplace_back();
        BenchImage& b = out.back();
        b.name = name;
        b.expectedText = e.text;
        b.expect.format = e.format;
        std::string err;
        if (!b.img.parse(bytes.data(), bytes.size(), path, &err)) {
            std::printf("%s\r\n", err.c_str());
            return false;
        }
    }
    for (BenchImage& b : out) b.expect.text = b.expectedText.c_str();   // after the vector stops moving
    return !out.empty();
}

void printLine(void*, const char* line) { std::printf("%s\r\n", line); }

void runBench(const char* title, iBarcodeDecoder& decoder, std::vector<BenchImage>& images, uint8_t* frame) {
    CatchingDecoder safe(decoder);
    DecodeBench     bench(safe, boardMicros);
    std::printf("\r\ndecode bench (Coral M7): frame %ux%u, %s, %u runs each\r\n", kFrame, kFrame, title, kRepeats);
    for (BenchImage& b : images) {
        GrayImage src;
        src.data = b.img.px.data();
        src.width = b.img.width;
        src.height = b.img.height;
        src.stride = b.img.width;
        bench.runScaled(b.name.c_str(), src, b.expect, DecodeBench::kDefaultScales, 6, frame, kFrame, kRepeats,
                        printLine, nullptr);
    }
    bench.runEmpty(frame, kFrame, kRepeats, printLine, nullptr);
    char line[200];
    DecodeBench::formatTotals(line, sizeof line, bench.totals());
    std::printf("%s\r\n", line);
    std::printf("exceptions escaping ZXing: %lu\r\n", static_cast<unsigned long>(safe.escaped()));
}

std::atomic<bool> g_buttonPressed{false};

[[noreturn]] void liveLoop(ZXingDecoder& harder, ZXingDecoder& fast, uint8_t* frame) {
    using namespace coralmicro;
    std::printf("\r\nlive: camera %ux%u grey, every frame decoded. User button: tryHarder <-> fast\r\n", kFrame,
                kFrame);
    if (!CameraTask::GetSingleton()->SetPower(true) || !CameraTask::GetSingleton()->Enable(CameraMode::kStreaming)) {
        std::printf("camera didn't start\r\n");
        vTaskSuspend(nullptr);
    }
    GpioConfigureInterrupt(Gpio::kUserButton, GpioInterruptMode::kIntModeFalling,
                           [] { g_buttonPressed = true; }, /*debounce_interval_us=*/50 * 1000);

    CameraFrameFormat fmt{CameraFormat::kY8, CameraFilterMethod::kBilinear, CameraRotation::k270,
                          kFrame, kFrame, /*preserve_ratio=*/false, frame, /*white_balance=*/false};
    bool            useFast = false;
    CatchingDecoder safeHarder(harder), safeFast(fast);
    BarcodeRead     reads[DecodeBench::kMaxReads];
    GrayImage       view;
    view.data = frame;
    view.width = kFrame;
    view.height = kFrame;
    view.stride = kFrame;

    uint32_t frames = 0, withCodes = 0, readsTotal = 0, grabFails = 0;
    uint64_t decodeSumUs = 0, decodeMaxUs = 0, grabSumUs = 0;
    uint64_t periodStart = TimerMicros();
    char     lastText[kMaxText + 1] = "";
    while (true) {
        if (g_buttonPressed.exchange(false)) {
            useFast = !useFast;
            std::printf("settings: %s\r\n", useFast ? "fast" : "tryHarder");
        }
        const uint64_t g0 = TimerMicros();
        if (!CameraTask::GetSingleton()->GetFrame({fmt})) {
            ++grabFails;
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        const uint64_t t0 = TimerMicros();
        const size_t   n = (useFast ? static_cast<iBarcodeDecoder&>(safeFast) : safeHarder).decode(view, reads,
                                                                                                 DecodeBench::kMaxReads);
        const uint64_t dt = TimerMicros() - t0;
        ++frames;
        grabSumUs += t0 - g0;
        decodeSumUs += dt;
        if (dt > decodeMaxUs) decodeMaxUs = dt;
        LedSet(Led::kUser, n > 0);
        if (n > 0) {
            ++withCodes;
            readsTotal += static_cast<uint32_t>(n);
            // Print a code when it changes (the camera sees it every frame).
            if (std::strcmp(reads[0].text, lastText) != 0) {
                for (size_t i = 0; i < n; ++i) {
                    std::printf("read %s \"%s\" in %lu.%03lu ms\r\n", formatName(reads[i].format), reads[i].text,
                                static_cast<unsigned long>(dt / 1000), static_cast<unsigned long>(dt % 1000));
                }
                std::strcpy(lastText, reads[0].text);
            }
        } else {
            lastText[0] = '\0';
        }
        const uint64_t now = TimerMicros();
        if (now - periodStart >= kSummaryMs * 1000ull && frames > 0) {
            const uint64_t span = now - periodStart;
            const uint64_t meanUs = decodeSumUs / frames;
            std::printf("[%s] %lu frames in %lu ms (%lu.%01lu fps), decode mean %lu.%03lu ms max %lu.%03lu ms, "
                        "grab mean %lu.%03lu ms, frames with a code %lu, reads %lu, grab failures %lu, escaped %lu\r\n",
                        useFast ? "fast" : "tryHarder", static_cast<unsigned long>(frames),
                        static_cast<unsigned long>(span / 1000),
                        static_cast<unsigned long>(frames * 1000000ull / span),
                        static_cast<unsigned long>((frames * 10000000ull / span) % 10),
                        static_cast<unsigned long>(meanUs / 1000), static_cast<unsigned long>(meanUs % 1000),
                        static_cast<unsigned long>(decodeMaxUs / 1000), static_cast<unsigned long>(decodeMaxUs % 1000),
                        static_cast<unsigned long>(grabSumUs / frames / 1000),
                        static_cast<unsigned long>(grabSumUs / frames % 1000), static_cast<unsigned long>(withCodes),
                        static_cast<unsigned long>(readsTotal), static_cast<unsigned long>(grabFails),
                        static_cast<unsigned long>(safeHarder.escaped() + safeFast.escaped()));
            std::printf("stack used %lu of %lu bytes\r\n", static_cast<unsigned long>(stackUsedBytes()),
                        static_cast<unsigned long>(kStackWords * sizeof(StackType_t)));
            frames = withCodes = readsTotal = grabFails = 0;
            decodeSumUs = decodeMaxUs = grabSumUs = 0;
            periodStart = now;
        }
    }
}

void benchTask(void*) {
    std::printf("\r\niVision decode bench on the Coral Dev Board Micro (M7)\r\n");
    printHeap("at start");
    std::printf("exception checks passed: %d of 2\r\n", zxingExceptionChecksPassed());
    // Pixels for the scaled frames and the camera: one frame, on the heap
    // (SDRAM). The decoders are static: ZXingDecoder is small, and nothing
    // here is freed.
    static std::vector<uint8_t> frame(static_cast<size_t>(kFrame) * kFrame);
    static ZXingDecoder         harder;
    static ZXingDecoder         fast(fastConfig());
    static std::vector<BenchImage> images;
    if (loadImages(images)) {
        std::printf("%u images from %s\r\n", static_cast<unsigned>(images.size()), kDir);
        runBench("tryHarder on", harder, images, frame.data());
        runBench("fast (tryHarder, tryRotate, tryDownscale off)", fast, images, frame.data());
        printHeap("after the bench");
        std::printf("stack used %lu of %lu bytes\r\n", static_cast<unsigned long>(stackUsedBytes()),
                    static_cast<unsigned long>(kStackWords * sizeof(StackType_t)));
    }
    liveLoop(harder, fast, frame.data());
}

}  // namespace

extern "C" [[noreturn]] void app_main(void* param) {
    (void)param;
    coralmicro::LedSet(coralmicro::Led::kStatus, true);
    g_stack = static_cast<StackType_t*>(malloc(kStackWords * sizeof(StackType_t)));
    if (g_stack == nullptr) {
        std::printf("no memory for the bench's stack\r\n");
        vTaskSuspend(nullptr);
    }
    for (size_t i = 0; i < kStackWords; ++i) g_stack[i] = kStackFill;
    xTaskCreateStatic(benchTask, "decode_bench", kStackWords, nullptr, tskIDLE_PRIORITY + 1, g_stack, &g_tcb);
    vTaskSuspend(nullptr);
    while (true) {
    }
}
