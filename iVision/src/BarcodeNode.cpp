#include "BarcodeNode.h"

namespace vision {

namespace {
// Long enough that nothing seen in a trigger's window is forgotten inside it.
constexpr uint32_t kForWholeWindow = 0x7FFFFFFFu;
}  // namespace

BarcodeNode::BarcodeNode(iBarcodeDecoder& decoder, iBarcodeSink& sink, const Config& cfg)
    : decoder_(decoder), sink_(sink), cfg_(cfg) {
    if (cfg_.codesPerTrigger == 0) cfg_.codesPerTrigger = 1;
    if (cfg_.codesPerTrigger > kMaxReads) cfg_.codesPerTrigger = kMaxReads;
}

void BarcodeNode::begin(uint32_t nowMs) {
    lastFrameMs_ = nowMs;
    stale_ = false;
}

uint64_t BarcodeNode::utcAt(uint32_t tMs, uint32_t nowMs) const {
    if (cfg_.clock.utcMs == nullptr) return 0;
    const uint64_t utc = cfg_.clock.utcMs(cfg_.clock.ctx);
    if (utc == 0) return 0;
    const int32_t ago = static_cast<int32_t>(nowMs - tMs);   // how long before now it happened
    return ago > 0 ? utc - static_cast<uint64_t>(ago) : utc + static_cast<uint64_t>(-static_cast<int64_t>(ago));
}

void BarcodeNode::emit(BarcodeEvent& e, uint32_t nowMs) {
    e.seq = ++seq_;
    e.utcMs = utcAt(e.tMs, nowMs);
    if (e.type == EventType::Read)
        ++st_.reads;
    else
        ++st_.noReads;
    sink_.onEvent(e);
}

void BarcodeNode::trigger(uint32_t tMs, uint32_t nowMs) {
    if (cfg_.mode != Mode::Triggered) return;
    ++st_.triggers;
    if (armed_) {
        ++st_.overlaps;
        closeWindow(nowMs);
    }
    armed_ = true;
    triggerMs_ = tMs;
    ++triggerSeq_;
    windowFrames_ = 0;
    windowFound_ = 0;
    filter_.clear();
}

void BarcodeNode::closeWindow(uint32_t nowMs) {
    if (!armed_) return;
    armed_ = false;
    if (windowFound_ == 0) {
        ev_ = BarcodeEvent();
        ev_.type = EventType::NoRead;
        ev_.trigger = triggerSeq_;
        ev_.tMs = triggerMs_;
        ev_.frames = windowFrames_;
        emit(ev_, nowMs);
    }
}

void BarcodeNode::onFrame(const Frame& f, uint32_t nowMs) {
    ++st_.frames;
    lastFrameMs_ = nowMs;
    stale_ = false;

    const bool triggered = cfg_.mode == Mode::Triggered;
    if (triggered) {
        if (!armed_) return;   // nothing to look for: no decoding, no CPU
        if (static_cast<int32_t>(f.tMs - triggerMs_) < 0) {
            ++st_.preTrigger;  // exposed before the box arrived
            return;
        }
        ++windowFrames_;
    }

    const uint64_t t0 = monoUs();
    const size_t   n = decoder_.decode(f.img, reads_, kMaxReads);
    const uint64_t t1 = monoUs();
    ++st_.decoded;
    const uint32_t us = static_cast<uint32_t>(t1 - t0);
    st_.decodeUsLast = us;
    if (us > st_.decodeUsMax) st_.decodeUsMax = us;

    for (size_t i = 0; i < n; ++i) {
        const BarcodeRead& r = reads_[i];
        if (!filter_.seen(r, nowMs, triggered ? kForWholeWindow : cfg_.goneMs)) {
            ++st_.repeats;
            continue;
        }
        ev_.type = EventType::Read;
        ev_.trigger = triggered ? triggerSeq_ : 0;
        ev_.frameSeq = f.seq;
        ev_.tMs = f.tMs;
        ev_.decodeUs = us;
        ev_.frames = triggered ? windowFrames_ : 1;
        ev_.read = r;
        emit(ev_, nowMs);
        if (triggered && ++windowFound_ >= cfg_.codesPerTrigger) {
            armed_ = false;   // done: the rest of this frame's codes are not for this box
            break;
        }
    }
}

void BarcodeNode::main(uint32_t nowMs) {
    if (armed_ && static_cast<int32_t>(nowMs - triggerMs_) >= static_cast<int32_t>(cfg_.windowMs)) closeWindow(nowMs);
    if (!stale_ && static_cast<int32_t>(nowMs - lastFrameMs_) >= static_cast<int32_t>(cfg_.frameTimeoutMs)) {
        stale_ = true;
        ++st_.staleEvents;
    }
}

}  // namespace vision
