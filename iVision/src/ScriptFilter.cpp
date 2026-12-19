#include "ScriptFilter.h"
#include <cstring>

namespace vision {

ScriptFilter::ScriptFilter(iBarcodeSink& next, const Config& cfg)
    : next_(next), cfg_(cfg) {
    if (cfg_.queueEvents == 0) cfg_.queueEvents = 1;
    if (cfg_.heldEvents == 0) cfg_.heldEvents = 1;
    queue_.reset(new BarcodeEvent[cfg_.queueEvents]);
    held_.reset(new Held[cfg_.heldEvents]);
}

void ScriptFilter::forward(BarcodeEvent& e) {
    std::lock_guard<std::mutex> lk(fwd_);
    e.seq = ++seq_;
    next_.onEvent(e);
}

void ScriptFilter::onEvent(const BarcodeEvent& e) {
    if (e.type != EventType::Read) {
        {
            std::lock_guard<std::mutex> lk(m_);
            ++st_.noReads;
        }
        BarcodeEvent copy = e;
        copy.label[0] = '\0';
        forward(copy);
        return;
    }
    std::lock_guard<std::mutex> lk(m_);
    ++st_.reads;
    if (!open_) {
        ++st_.closed;
        return;
    }
    if (count_ == cfg_.queueEvents) {
        ++st_.dropped;   // keep the older ones: they came first
        return;
    }
    queue_[(head_ + count_) % cfg_.queueEvents] = e;
    ++count_;
    ++st_.queued;
    st_.queue = static_cast<uint32_t>(count_);
    if (st_.queue > st_.queuePeak) st_.queuePeak = st_.queue;
    cv_.notify_all();
}

void ScriptFilter::setOpen(bool open) {
    std::lock_guard<std::mutex> lk(m_);
    open_ = open;
    if (!open) {
        st_.closed += static_cast<uint32_t>(count_);
        count_ = 0;
        st_.queue = 0;
    }
    cv_.notify_all();
}

bool ScriptFilter::isOpen() const {
    std::lock_guard<std::mutex> lk(m_);
    return open_;
}

void ScriptFilter::wake() {
    std::lock_guard<std::mutex> lk(m_);
    woken_ = true;
    cv_.notify_all();
}

bool ScriptFilter::next(upy::Code& out, uint32_t waitMs) {
    std::unique_lock<std::mutex> lk(m_);
    if (count_ == 0 && waitMs > 0) {
        cv_.wait_for(lk, std::chrono::milliseconds(waitMs), [this] { return count_ > 0 || woken_; });
    }
    woken_ = false;
    if (count_ == 0) {
        asked_ = true;
        return false;
    }
    asked_ = false;
    // Into the held ring: its strings stay put until heldEvents more codes.
    const uint32_t token = nextToken_++;
    if (nextToken_ == 0) nextToken_ = 1;   // 0 names nothing
    Held& h = held_[token % cfg_.heldEvents];
    h.token = token;
    h.sent = false;
    h.e = queue_[head_];
    head_ = (head_ + 1) % cfg_.queueEvents;
    --count_;
    st_.queue = static_cast<uint32_t>(count_);
    ++st_.taken;
    out.token = token;
    out.seq = h.e.seq;
    out.trigger = h.e.trigger;
    out.tMs = h.e.tMs;
    out.utcMs = h.e.utcMs;
    out.format = formatName(h.e.read.format);
    out.text = h.e.read.text;
    out.len = h.e.read.len;
    out.truncated = h.e.read.truncated;
    return true;
}

bool ScriptFilter::accept(uint32_t token, const char* label) {
    BarcodeEvent e;
    {
        std::lock_guard<std::mutex> lk(m_);
        Held& h = held_[token % cfg_.heldEvents];
        if (token == 0 || h.token != token || h.sent) {
            ++st_.refused;
            return false;
        }
        h.sent = true;
        ++st_.accepted;
        e = h.e;
    }
    size_t n = 0;
    if (label != nullptr) {
        while (label[n] != '\0' && n < kMaxLabel) ++n;
        std::memcpy(e.label, label, n);
    }
    e.label[n] = '\0';
    forward(e);
    return true;
}

bool ScriptFilter::idle() const {
    std::lock_guard<std::mutex> lk(m_);
    return count_ == 0 && asked_;
}

ScriptFilter::Stats ScriptFilter::stats() const {
    std::lock_guard<std::mutex> lk(m_);
    return st_;
}

}  // namespace vision
