#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>
#include "PnmImage.h"
#include "iCamera.h"

namespace vision {

// A camera that plays still images: every .pgm and .ppm in a folder, in
// name order (or one file), at fps, from its own thread. For the bench
// (photos of real labels) and the tests. The files are read in start();
// none may be larger than the FrameSlot it feeds.
class PnmFileCamera : public iCamera {
public:
    struct Config {
        std::string path;           // a folder, or one file
        uint32_t    fps = 10;
        bool        loop = false;   // play again from the first after the last
        uint32_t (*nowMs)() = nullptr;   // the node's clock; CLOCK_MONOTONIC ms if null
    };

    explicit PnmFileCamera(const Config& cfg) : cfg_(cfg) {}
    ~PnmFileCamera() override { stop(); }

    bool        start(iFrameSink& sink) override;
    void        stop() override;
    const char* error() const override { return err_.c_str(); }
    CameraStats stats() const override;

    // Once the last file has been played (loop false).
    bool finished() const { return finished_.load(); }
    size_t images() const { return imgs_.size(); }

    static uint32_t monotonicMs();

private:
    void run(iFrameSink* sink);

    Config                 cfg_;
    std::string            err_;
    std::vector<PnmImage>  imgs_;
    std::thread            thread_;
    std::atomic<bool>      stop_{false};
    std::atomic<bool>      finished_{false};
    std::atomic<uint32_t>  frames_{0};
};

}  // namespace vision
