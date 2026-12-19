#pragma once
#include <cstddef>
#include <cstdint>
#include "BarcodeFilter.h"
#include "FrameSlot.h"
#include "iBarcodeDecoder.h"
#include "iBarcodeSink.h"

namespace vision {

// The barcode node's logic: frames in, events out. It owns nothing; the
// decoder and the sink are injected and must outlive it.
//
// Two modes:
//  - Continuous: every frame is decoded; each code is reported when it
//    comes into view, and again only after it has been out of view for
//    goneMs (BarcodeFilter).
//  - Triggered: frames are ignored until trigger() (the photoeye saw a
//    box). Frames exposed after the trigger are decoded for windowMs; the
//    window closes after codesPerTrigger different codes, or at its end
//    with a NoRead if nothing was read. So with codesPerTrigger 1 every
//    trigger gets exactly one event, Read or NoRead. Frames exposed before
//    the trigger (still in flight when it came) are skipped: they show the
//    belt before the box arrived. A trigger while a window is open closes
//    that window first (its NoRead if it read nothing) and is counted as
//    an overlap: boxes closer together than the window.
//
// Polled and explicit, like the drivers: the owner's thread calls
// onFrame() for each frame and main() at least every few tens of ms (the
// window's end and the camera check run there). One thread; nothing
// blocks except the decoder's own CPU work. Times are the node's ms clock
// (signed differences, so it may wrap).
//
// The camera check: no frame for frameTimeoutMs makes cameraStale() true
// until the next frame (stats().staleEvents counts the times it went so).
class BarcodeNode {
public:
    enum class Mode : uint8_t { Continuous, Triggered };

    // Wall clock and a microsecond clock for the decode time; both optional.
    struct Clock {
        uint64_t (*utcMs)(void* ctx) = nullptr;   // Unix ms, or 0 when not known yet
        uint64_t (*monoUs)(void* ctx) = nullptr;  // any monotonic microseconds
        void*    ctx = nullptr;
    };

    struct Config {
        Mode     mode = Mode::Continuous;
        uint32_t goneMs = 1000;          // continuous: out of view this long before it's new again
        uint32_t windowMs = 1000;        // triggered: how long to look after a trigger
        uint8_t  codesPerTrigger = 1;    // triggered: different codes that close the window (1..kMaxReads)
        uint32_t frameTimeoutMs = 1000;  // no frame for this long: the camera is stale
        Clock    clock;
    };

    struct Stats {
        uint32_t frames = 0;          // given to onFrame()
        uint32_t decoded = 0;         // run through the decoder
        uint32_t reads = 0;           // Read events
        uint32_t noReads = 0;         // NoRead events
        uint32_t repeats = 0;         // reads of codes already reported (not sent again)
        uint32_t triggers = 0;
        uint32_t overlaps = 0;        // triggers that came while a window was open
        uint32_t preTrigger = 0;      // frames skipped as exposed before the trigger
        uint32_t staleEvents = 0;     // times the camera went quiet for frameTimeoutMs
        uint32_t decodeUsLast = 0;
        uint32_t decodeUsMax = 0;
    };

    static constexpr size_t kMaxReads = 8;   // codes taken from one frame

    BarcodeNode(iBarcodeDecoder& decoder, iBarcodeSink& sink, const Config& cfg);

    BarcodeNode(const BarcodeNode&) = delete;
    BarcodeNode& operator=(const BarcodeNode&) = delete;

    // Starts the clocks (the camera check counts from here). Call once.
    void begin(uint32_t nowMs);

    // A box arrived: triggered mode looks from tMs on (the photoeye's
    // edge, node clock). Ignored in continuous mode.
    void trigger(uint32_t tMs, uint32_t nowMs);

    void onFrame(const Frame& f, uint32_t nowMs);
    void main(uint32_t nowMs);

    bool         armed() const { return armed_; }
    bool         cameraStale() const { return stale_; }
    const Stats& stats() const { return st_; }
    const Config& config() const { return cfg_; }

private:
    void     closeWindow(uint32_t nowMs);
    void     emit(BarcodeEvent& e, uint32_t nowMs);
    uint64_t utcAt(uint32_t tMs, uint32_t nowMs) const;
    uint64_t monoUs() const { return cfg_.clock.monoUs ? cfg_.clock.monoUs(cfg_.clock.ctx) : 0; }

    iBarcodeDecoder& decoder_;
    iBarcodeSink&    sink_;
    Config           cfg_;
    BarcodeFilter    filter_;
    BarcodeRead      reads_[kMaxReads];
    BarcodeEvent     ev_;          // built here, not on the stack (about 0.6 KB)
    Stats            st_;
    uint32_t         seq_ = 0;
    uint32_t         triggerSeq_ = 0;
    bool             armed_ = false;
    uint32_t         triggerMs_ = 0;
    uint16_t         windowFrames_ = 0;
    uint8_t          windowFound_ = 0;
    uint32_t         lastFrameMs_ = 0;
    bool             stale_ = false;
};

}  // namespace vision
