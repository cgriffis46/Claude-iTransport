#include "FrameSlot.h"
#include <chrono>
#include <cstring>

namespace vision {

FrameSlot::FrameSlot(uint16_t maxWidth, uint16_t maxHeight)
    : maxW_(maxWidth),
      maxH_(maxHeight),
      bufA_(new uint8_t[static_cast<size_t>(maxWidth) * maxHeight]),
      bufB_(new uint8_t[static_cast<size_t>(maxWidth) * maxHeight]),
      front_(bufA_.get()),
      back_(bufB_.get()) {}

void FrameSlot::onFrame(const GrayImage& img, uint32_t seq, uint32_t tMs) {
    std::unique_lock<std::mutex> lk(m_);
    ++st_.offered;
    if (closed_) return;
    if (!img.valid() || img.width > maxW_ || img.height > maxH_) {
        ++st_.tooBig;
        return;
    }
    if (pending_) ++st_.dropped;   // the decoder never saw it: the newest wins
    // Packed rows (stride = width) in the back buffer, which the decoder
    // never touches until take() swaps it to the front.
    for (uint16_t y = 0; y < img.height; ++y)
        std::memcpy(back_ + static_cast<size_t>(y) * img.width, img.data + static_cast<size_t>(y) * img.stride,
                    img.width);
    backFrame_.img.data = back_;
    backFrame_.img.width = img.width;
    backFrame_.img.height = img.height;
    backFrame_.img.stride = img.width;
    backFrame_.seq = seq;
    backFrame_.tMs = tMs;
    pending_ = true;
    lk.unlock();
    cv_.notify_one();
}

bool FrameSlot::take(Frame& out, uint32_t timeoutMs) {
    std::unique_lock<std::mutex> lk(m_);
    if (!cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs), [this] { return pending_ || closed_; })) return false;
    if (closed_) return false;
    uint8_t* t = front_;
    front_ = back_;
    back_ = t;
    frontFrame_ = backFrame_;
    pending_ = false;
    ++st_.taken;
    out = frontFrame_;
    return true;
}

void FrameSlot::close() {
    {
        std::lock_guard<std::mutex> lk(m_);
        closed_ = true;
    }
    cv_.notify_all();
}

FrameSlot::Stats FrameSlot::stats() const {
    std::lock_guard<std::mutex> lk(m_);
    return st_;
}

}  // namespace vision
