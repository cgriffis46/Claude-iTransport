#pragma once
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include "iBarcodeSink.h"
#include "iCodeSource.h"

namespace vision {

// A customer's MicroPython program between the node and the cloud: it sees
// every code the node reads (iMicroPython's `barcode` module) and sends on
// only those it wants, usually by a regular expression:
//
//   import barcode, re
//   wanted = re.compile(r"^\d{13}$")
//   while True:
//       code = barcode.next()
//       if wanted.match(code.text):
//           barcode.accept(code, "carton")
//
// BarcodeNode -> ScriptFilter -> the next sink (MqttBarcodeSink).
//  - onEvent() (the node's thread) queues a Read for the program and never
//    waits: a full queue drops the newest and counts it. A NoRead goes
//    straight on: it is the trigger's outcome, not a code to choose.
//  - next() and accept() are the program's thread's (upy::iCodeSource).
//    An accepted code goes on with the program's label, from that thread.
//  - What goes on is numbered again (seq from 1, every event this filter
//    sends), so a gap still means a message lost on the way, never a code
//    the program passed over. The node's own seq is the program's to see.
//  - While no program runs (setOpen(false): it ended, failed or was never
//    started) Reads are dropped and counted, never sent unfiltered.
//
// In triggered mode a trigger whose codes the program all passes over gets
// no event at all (no NoRead): the receiver sees the trigger numbers skip.
//
// Advisory only, like everything the node sends: a program's verdict must
// never be part of a safety function.
class ScriptFilter : public iBarcodeSink, public upy::iCodeSource {
public:
    struct Config {
        size_t queueEvents = 16;   // Reads waiting for the program
        size_t heldEvents = 8;     // the last codes next() gave, which accept() may name
    };

    struct Stats {
        uint32_t reads = 0;        // Reads from the node
        uint32_t queued = 0;
        uint32_t dropped = 0;      // the queue was full
        uint32_t closed = 0;       // no program ran (or the queue's codes when it ended)
        uint32_t taken = 0;        // given to the program
        uint32_t accepted = 0;     // sent on
        uint32_t refused = 0;      // accept() of a code too old or sent already
        uint32_t noReads = 0;      // NoReads passed on
        uint32_t queue = 0;        // waiting now
        uint32_t queuePeak = 0;
    };

    ScriptFilter(iBarcodeSink& next, const Config& cfg);

    ScriptFilter(const ScriptFilter&) = delete;
    ScriptFilter& operator=(const ScriptFilter&) = delete;

    // iBarcodeSink, the node's thread.
    void onEvent(const BarcodeEvent& e) override;

    // The program runs (true) or has ended (false: what waits is dropped).
    // Open it before the program starts, so nothing read meanwhile is lost.
    void setOpen(bool open);
    bool isOpen() const;

    // upy::iCodeSource, the program's thread.
    bool next(upy::Code& out, uint32_t waitMs) override;
    bool accept(uint32_t token, const char* label) override;

    // Wakes a waiting next() (stopping).
    void wake();

    // Nothing waits and the program has come back for more since it took the
    // last code (it has dealt with it): for a clean end after still images.
    bool idle() const;

    Stats stats() const;

private:
    struct Held {
        uint32_t     token = 0;
        bool         sent = false;
        BarcodeEvent e;
    };

    void forward(BarcodeEvent& e);   // numbers and sends on; under fwd_

    iBarcodeSink&                   next_;
    Config                          cfg_;
    std::unique_ptr<BarcodeEvent[]> queue_;
    size_t                          head_ = 0;
    size_t                          count_ = 0;
    std::unique_ptr<Held[]>         held_;
    uint32_t                        nextToken_ = 1;
    bool                            open_ = false;
    bool                            woken_ = false;
    bool                            asked_ = false;   // the last next() found nothing
    uint32_t                        seq_ = 0;
    mutable std::mutex              m_;     // the queue, the held codes, stats
    std::mutex                      fwd_;   // one event at a time to next_, numbered in order
    std::condition_variable         cv_;
    Stats                           st_;
};

}  // namespace vision
