#pragma once
#include <cstdint>
#include "VisionTypes.h"

namespace vision {

// Where a camera delivers its frames. Called on the camera's own thread
// (libcamera's, or a file camera's): it must not block or take long.
// FrameSlot is the usual one: it copies the frame and returns.
class iFrameSink {
public:
    virtual ~iFrameSink() = default;

    // img is valid only during the call. seq counts frames from the
    // camera's start; tMs is when the frame was exposed, in the same
    // millisecond clock as the node's nowMs (CLOCK_MONOTONIC on Linux).
    virtual void onFrame(const GrayImage& img, uint32_t seq, uint32_t tMs) = 0;
};

struct CameraStats {
    uint32_t frames = 0;   // delivered to the sink
    uint32_t errors = 0;   // frames the camera gave up on (cancelled, failed)
};

// A source of grey frames: LibcameraCamera (hw/linux) for a Pi camera,
// PgmFileCamera for still images (the bench, the tests).
class iCamera {
public:
    virtual ~iCamera() = default;

    // Starts delivering frames to sink (not owned; must outlive stop()).
    // false: see error().
    virtual bool start(iFrameSink& sink) = 0;
    // No more calls to the sink once this returns.
    virtual void stop() = 0;

    virtual const char* error() const = 0;
    virtual CameraStats stats() const = 0;
};

}  // namespace vision
