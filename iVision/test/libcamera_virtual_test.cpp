// LibcameraCamera on libcamera's virtual camera (a libcamera built with
// -Dpipelines=virtual): the JPEG scenes of test/images played as camera
// frames (decoded and scaled by libcamera into NV12), through FrameSlot,
// ZXingDecoder and BarcodeNode, as the Pi runs them.
//
// It writes libcamera's virtual.yaml into LIBCAMERA_VIRTUAL_DATA
// (share/libcamera of that build) and puts back what was there after.
// What it shows: the libcamera side of the code (configuration, buffers,
// mapping, requests, timestamps, stopping) works on libcamera's own
// classes. What it can't: a real sensor, the Pi's ISP, or real controls.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include "BarcodeNode.h"
#include "FrameSlot.h"
#include "LibcameraCamera.h"
#include "ZXingDecoder.h"

using namespace vision;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const std::string& what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("  FAIL: %s\n", what.c_str());
    }
}

static std::string slurp(const std::string& p) {
    std::ifstream     f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
static bool spit(const std::string& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary);
    f << data;
    return static_cast<bool>(f);
}

struct RecordingSink : iBarcodeSink {
    std::vector<BarcodeEvent> events;
    void onEvent(const BarcodeEvent& e) override { events.push_back(e); }
};

int main() {
    setenv("LIBCAMERA_LOG_LEVELS", "*:ERROR", 1);
    const std::string conf = std::string(LIBCAMERA_VIRTUAL_DATA) + "/pipeline/virtual/virtual.yaml";
    const bool        hadConf = access(conf.c_str(), F_OK) == 0;
    const std::string oldConf = hadConf ? slurp(conf) : "";

    char dir[] = "/tmp/vision_virtual_XXXXXX";
    check(mkdtemp(dir) != nullptr, "temp folder");
    const char* scenes[] = {"scene_none.jpg", "scene_ean13.jpg", "scene_two.jpg"};
    for (int i = 0; i < 3; ++i)
        check(spit(std::string(dir) + "/" + std::to_string(i) + ".jpg",
                   slurp(std::string(VISION_TEST_IMAGES) + "/" + scenes[i])),
              std::string("copied ") + scenes[i]);
    const std::string yaml = std::string("%YAML 1.1\n---\n\"iVisionTest\":\n  supported_formats:\n  - width: 640\n"
                                         "    height: 480\n    frame_rates:\n    - 30\n  frames:\n    path: \"") +
                             dir + "/\"\n  model: \"iVision test camera\"\n";
    check(spit(conf, yaml), "wrote " + conf);

    std::printf("Cameras\n");
    const std::vector<std::string> ids = LibcameraCamera::list();
    for (const std::string& id : ids) std::printf("  %s\n", id.c_str());
    check(ids.size() == 1, "libcamera sees the virtual camera");

    std::printf("Reading through libcamera\n");
    FrameSlot               slot(640, 480);
    LibcameraCamera::Config cc;
    cc.width = 640;
    cc.height = 480;
    cc.fps = 30;
    cc.exposureUs = 500;   // the virtual camera ignores them; the code that sets them runs
    cc.gain = 2.0f;
    LibcameraCamera cam(cc);
    const bool started = cam.start(slot);   // before error() is read
    check(started, std::string("the camera starts: ") + cam.error());
    std::printf("  %s, %ux%u %s\n", cam.cameraName().c_str(), cam.width(), cam.height(), cam.pixelFormat());
    check(cam.width() == 640 && cam.height() == 480, "640x480");
    check(std::strcmp(cam.pixelFormat(), "YUV420") == 0 || std::strcmp(cam.pixelFormat(), "NV12") == 0,
          "a YUV format with Y first");

    ZXingDecoder        dec;
    RecordingSink       sink;
    BarcodeNode::Config nc;
    nc.goneMs = 1000;   // the scenes come round every 100 ms: each code reported once
    BarcodeNode node(dec, sink, nc);
    const uint32_t start = LibcameraCamera::nowMs();
    node.begin(start);
    uint32_t frames = 0, lastSeq = 0, backwards = 0, farOff = 0, prevT = 0;
    bool     first = true;
    while (static_cast<int32_t>(LibcameraCamera::nowMs() - start) < 4000) {
        Frame f;
        if (!slot.take(f, 100)) continue;
        const uint32_t now = LibcameraCamera::nowMs();
        if (!first && (f.seq <= lastSeq || static_cast<int32_t>(f.tMs - prevT) < 0)) ++backwards;
        if (static_cast<int32_t>(now - f.tMs) < 0 || static_cast<int32_t>(now - f.tMs) > 500) ++farOff;
        first = false;
        lastSeq = f.seq;
        prevT = f.tMs;
        ++frames;
        node.onFrame(f, now);
        node.main(now);
    }
    cam.stop();
    const CameraStats cs = cam.stats();
    std::printf("  %u frames from the camera, %u decoded, %u dropped by the slot, %u errors\n", cs.frames, frames,
                slot.stats().dropped, cs.errors);
    check(cs.frames >= 90 && cs.frames <= 150, "about 30 frames a second for 4 s");
    check(cs.errors == 0 && cam.clockMismatches() == 0, "no failed frames, timestamps on the node's clock");
    check(backwards == 0, "sequence and time only move forward");
    check(farOff == 0, "each frame's time is within 500 ms before it was taken");

    bool ean = false, c128 = false, qr = false;
    for (const BarcodeEvent& e : sink.events) {
        std::printf("  event %u: %s '%s' (frame %u, %u us)\n", e.seq, formatName(e.read.format), e.read.text,
                    e.frameSeq, e.decodeUs);
        if (e.read.format == BarcodeFormat::EAN13 && std::strcmp(e.read.text, "4006381333931") == 0) ean = true;
        if (e.read.format == BarcodeFormat::Code128 && std::strcmp(e.read.text, "PALLET-77") == 0) c128 = true;
        if (e.read.format == BarcodeFormat::QRCode && std::strcmp(e.read.text, "LOT 2026-12-17 A") == 0) qr = true;
    }
    check(ean && c128 && qr, "all three codes read from libcamera's frames");
    check(sink.events.size() == 3, "each reported once though it comes round every 100 ms");

    // Started again, and a camera that isn't there.
    check(cam.start(slot), "starts again after stop()");
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    cam.stop();
    check(cam.stats().frames > 0, "and delivers");
    LibcameraCamera::Config bad = cc;
    bad.cameraId = "no-such-camera";
    LibcameraCamera none(bad);
    const bool noneStarted = none.start(slot);
    check(!noneStarted && std::strstr(none.error(), "no camera") != nullptr, "an unknown id is refused");

    if (hadConf)
        spit(conf, oldConf);
    else
        std::remove(conf.c_str());
    check(std::system((std::string("rm -rf ") + dir).c_str()) == 0, "temp folder removed");
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
