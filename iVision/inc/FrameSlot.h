#pragma once
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include "iCamera.h"

namespace vision {

// A frame as the decoding thread gets it: the image and when it was taken.
struct Frame {
    GrayImage img;
    uint32_t  seq = 0;
    uint32_t  tMs = 0;
};

// The camera -> decoder hand-over: a queue one frame deep, newest wins.
// The camera's thread copies each frame in (onFrame) and returns; the
// decoding thread take()s the newest. A frame still waiting when the next
// arrives is overwritten and counted as dropped: while the decoder is
// busy, old frames are thrown away rather than queued, so the decoder
// always works on what the camera sees now and never falls behind (the
// owner's depth-one flow control).
//
// Two buffers of maxWidth x maxHeight, allocated once in the constructor
// (the one allocation; this is Linux code). The camera writes only the
// back buffer, the decoder reads only the front one, and take() swaps
// them under the lock, so neither waits on the other's work: the camera
// waits only for the copy of a frame, the decoder only for the swap.
// One producer thread, one consumer thread.
class FrameSlot : public iFrameSink {
public:
    struct Stats {
        uint32_t offered = 0;   // frames given by the camera
        uint32_t taken = 0;     // frames handed to the decoder
        uint32_t dropped = 0;   // overwritten before they were taken
        uint32_t tooBig = 0;    // larger than maxWidth x maxHeight: refused
    };

    FrameSlot(uint16_t maxWidth, uint16_t maxHeight);

    FrameSlot(const FrameSlot&) = delete;
    FrameSlot& operator=(const FrameSlot&) = delete;

    // iFrameSink, on the camera's thread.
    void onFrame(const GrayImage& img, uint32_t seq, uint32_t tMs) override;

    // Waits up to timeoutMs for a frame. true: out holds the newest one,
    // valid until the next take(). false: none came, or close() was called.
    bool take(Frame& out, uint32_t timeoutMs);

    // Wakes a waiting take() and makes every later one return false.
    void close();

    Stats stats() const;

private:
    const uint16_t             maxW_, maxH_;
    std::unique_ptr<uint8_t[]> bufA_, bufB_;
    uint8_t*                   front_;   // the decoder's
    uint8_t*                   back_;    // the camera's
    Frame                      backFrame_, frontFrame_;
    bool                       pending_ = false;
    bool                       closed_ = false;
    mutable std::mutex         m_;
    std::condition_variable    cv_;
    Stats                      st_;
};

}  // namespace vision
