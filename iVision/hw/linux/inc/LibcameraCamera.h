#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include "iCamera.h"

namespace libcamera {
class Camera;
class CameraManager;
class FrameBufferAllocator;
class Request;
class Stream;
}  // namespace libcamera

namespace vision {

// A Raspberry Pi camera (any libcamera camera) as an iCamera: the Y plane
// of a YUV420/NV12 stream, handed to the sink from libcamera's completion
// thread, the request queued again at once.
//
// Settings for reading labels on a moving belt: a fixed frame rate, and a
// fixed exposure and gain when given (a short exposure stops motion blur;
// see README.md for the arithmetic). 0 leaves them to the camera's AE.
//
// Timestamps: libcamera's SensorTimestamp, in ns. Its documentation says
// CLOCK_BOOTTIME; the Pi's pipeline takes it from V4L2 and the virtual one
// from std::steady_clock, both CLOCK_MONOTONIC (the two are equal on a Pi
// that never suspends). The node's clock is CLOCK_MONOTONIC (nowMs()); a
// stamp more than 2 s from it is replaced by the completion time and
// counted (clockMismatches()).
//
// The buffers are dmabufs mapped once at start(); each read of a frame is
// bracketed by DMA_BUF_IOCTL_SYNC so the CPU sees what the ISP wrote.
//
// Checked against libcamera v0.8.0+rpt20261104 (Raspberry Pi's fork) and
// run there on its virtual camera (test/libcamera_virtual_test.cpp); not
// on a Pi camera.
class LibcameraCamera : public iCamera {
public:
    struct Config {
        std::string cameraId;          // "" the first camera; else libcamera's id (`rpicam-hello --list-cameras`)
        uint16_t    width = 1456;      // the Global Shutter Camera's full size
        uint16_t    height = 1088;
        uint32_t    fps = 60;          // 0: the camera's default
        uint32_t    exposureUs = 0;    // 0: automatic
        float       gain = 0;          // analogue; 0: automatic
        uint8_t     buffers = 4;
    };

    explicit LibcameraCamera(const Config& cfg);
    ~LibcameraCamera() override;

    LibcameraCamera(const LibcameraCamera&) = delete;
    LibcameraCamera& operator=(const LibcameraCamera&) = delete;

    bool        start(iFrameSink& sink) override;
    void        stop() override;
    const char* error() const override { return err_.c_str(); }
    CameraStats stats() const override;

    // What the camera agreed to (after start()).
    uint16_t    width() const { return w_; }
    uint16_t    height() const { return h_; }
    const char* pixelFormat() const { return fmt_.c_str(); }
    std::string cameraName() const { return name_; }
    uint32_t    clockMismatches() const { return clockMismatches_.load(); }

    // The cameras libcamera sees, one id per entry.
    static std::vector<std::string> list();

    // CLOCK_MONOTONIC in ms: the node's clock.
    static uint32_t nowMs();

private:
    void onRequest(libcamera::Request* r);
    void fail(const std::string& why);

    struct Mapping {
        uint8_t* base = nullptr;
        size_t   len = 0;
        int      fd = -1;
        size_t   yOffset = 0;
    };

    Config                                          cfg_;
    std::string                                     err_, fmt_, name_;
    std::unique_ptr<libcamera::CameraManager>       cm_;
    std::shared_ptr<libcamera::Camera>              camera_;
    std::unique_ptr<libcamera::FrameBufferAllocator> alloc_;
    std::vector<std::unique_ptr<libcamera::Request>> requests_;
    std::vector<Mapping>                            maps_;   // by buffer, the same order as requests_
    libcamera::Stream*                              stream_ = nullptr;
    iFrameSink*                                     sink_ = nullptr;
    uint16_t                                        w_ = 0, h_ = 0;
    uint32_t                                        stride_ = 0;
    bool                                            acquired_ = false, started_ = false;
    std::atomic<bool>                               running_{false};
    std::atomic<uint32_t>                           frames_{0}, errors_{0}, clockMismatches_{0};
    uint32_t                                        seq_ = 0;
};

}  // namespace vision
