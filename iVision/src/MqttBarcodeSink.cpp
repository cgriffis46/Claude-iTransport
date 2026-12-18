#include "MqttBarcodeSink.h"
#include <chrono>
#include <cstring>

namespace vision {

MqttBarcodeSink::MqttBarcodeSink(iPublisher& pub, const Config& cfg)
    : pub_(pub), cfg_(cfg), box_(new Msg[cfg.outboxEvents ? cfg.outboxEvents : 1]) {
    if (cfg_.outboxEvents == 0) cfg_.outboxEvents = 1;
}

void MqttBarcodeSink::onEvent(const BarcodeEvent& e) {
    {
        std::lock_guard<std::mutex> lk(m_);
        if (count_ == cfg_.outboxEvents) {
            ++st_.lost;   // keep the older ones: the receiver sees the gap in seq
            return;
        }
        // The slot past the newest: pump() never reads it until count_ covers it.
        Msg& m = box_[(head_ + count_) % cfg_.outboxEvents];
        const size_t n = encodeEventJson(e, cfg_.id, m.json, sizeof m.json);
        if (n == 0) {
            ++st_.tooBig;
            return;
        }
        m.len = static_cast<uint16_t>(n);
        ++count_;
        ++st_.queued;
        st_.outbox = static_cast<uint32_t>(count_);
        if (st_.outbox > st_.outboxPeak) st_.outboxPeak = st_.outbox;
    }
    cv_.notify_one();
}

void MqttBarcodeSink::setStatus(const NodeStatus& s) {
    {
        std::lock_guard<std::mutex> lk(m_);
        if (statusLen_ != 0) ++st_.statusSkipped;
        statusLen_ = encodeStatusJson(s, cfg_.id, status_, sizeof status_);
    }
    cv_.notify_one();
}

bool MqttBarcodeSink::pump(uint32_t timeoutMs) {
    std::unique_lock<std::mutex> lk(m_);
    if (!cv_.wait_for(lk, std::chrono::milliseconds(timeoutMs),
                      [this] { return closed_ || count_ > 0 || statusLen_ > 0; }))
        return false;
    if (closed_) return false;

    if (statusLen_ > 0 && cfg_.statusTopic != nullptr) {
        const size_t n = statusLen_;
        std::memcpy(statusOut_, status_, n);
        statusLen_ = 0;
        lk.unlock();
        const bool ok = pub_.publish(cfg_.statusTopic, statusOut_, n, 0);
        lk.lock();
        if (ok)
            ++st_.statusSent;
        else
            ++st_.statusSkipped;   // status is QoS 0: a newer one will follow
    } else {
        statusLen_ = 0;
    }

    while (count_ > 0 && !closed_) {
        // The oldest stays in the outbox while it's being published:
        // onEvent() only writes past the newest, and only pump() moves head_.
        const Msg& m = box_[head_];
        lk.unlock();
        const bool ok = pub_.publish(cfg_.readTopic, m.json, m.len, cfg_.qos);
        lk.lock();
        if (!ok) {
            ++st_.refused;
            return true;
        }
        head_ = (head_ + 1) % cfg_.outboxEvents;
        --count_;
        ++st_.published;
        st_.outbox = static_cast<uint32_t>(count_);
    }
    return false;
}

void MqttBarcodeSink::close() {
    {
        std::lock_guard<std::mutex> lk(m_);
        closed_ = true;
    }
    cv_.notify_all();
}

MqttBarcodeSink::Stats MqttBarcodeSink::stats() const {
    std::lock_guard<std::mutex> lk(m_);
    return st_;
}

}  // namespace vision
