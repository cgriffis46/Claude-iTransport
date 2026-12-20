#pragma once
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include "BarcodeJson.h"
#include "iBarcodeSink.h"

namespace vision {

// Something that publishes MQTT messages. On the Pi it is iNetTransport's
// xMqttClient (XMqttPublisher.h); in the tests, a fake.
class iPublisher {
public:
    virtual ~iPublisher() = default;
    // true: the client has taken the message (QoS 1: kept until the broker
    // acknowledges it, even across reconnects). false: not now (not
    // connected for QoS 0, every QoS 1 slot waiting); try again later.
    // Must not wait long.
    virtual bool publish(const char* topic, const void* data, size_t len, uint8_t qos) = 0;
};

// Barcode events to MQTT (AWS IoT Core on the Pi): each event becomes the
// JSON of BarcodeJson.h on readTopic, QoS 1; the node's status goes to
// statusTopic, QoS 0.
//
// onEvent() (the node's thread) only encodes into an outbox and returns;
// pump() (a publisher thread of its own) hands the oldest message to the
// iPublisher and takes it off only once it's taken, so nothing is lost or
// reordered while the broker is away: messages wait and go out in order
// when it's back. The outbox holds outboxEvents messages; when it is full
// a new event is thrown away and counted (lost), never an older one (the
// receiver sees the gap in seq). Status is one slot, newest wins: an old
// status isn't worth sending.
//
// QoS 1 delivers at least once: the receiver drops repeats by (node, boot,
// seq). Messages still in the outbox or the client's in-flight slots when
// the program ends are lost (no store on disk).
//
// The outbox (outboxEvents x kMaxEventJson) is allocated once, in the
// constructor.
class MqttBarcodeSink : public iBarcodeSink {
public:
    struct Config {
        const char*  readTopic = nullptr;     // e.g. "dt/<thing>/barcode"; must outlive the sink
        const char*  statusTopic = nullptr;   // e.g. "dt/<thing>/status"
        NodeIdentity id;                      // its strings must outlive the sink
        uint8_t      qos = 1;                 // for events
        size_t       outboxEvents = 64;
    };

    struct Stats {
        uint32_t queued = 0;       // events encoded into the outbox
        uint32_t published = 0;    // events the publisher took
        uint32_t lost = 0;         // events thrown away: the outbox was full
        uint32_t tooBig = 0;       // events that didn't encode (can't happen with kMaxEventJson)
        uint32_t refused = 0;      // publish() calls that said not now
        uint32_t statusSent = 0;
        uint32_t statusSkipped = 0;   // replaced by a newer one, or refused
        uint32_t outbox = 0;       // waiting now
        uint32_t outboxPeak = 0;
    };

    MqttBarcodeSink(iPublisher& pub, const Config& cfg);

    MqttBarcodeSink(const MqttBarcodeSink&) = delete;
    MqttBarcodeSink& operator=(const MqttBarcodeSink&) = delete;

    // iBarcodeSink: encode and queue; never waits on the network.
    void onEvent(const BarcodeEvent& e) override;

    // Queues the status (replacing one not yet sent).
    void setStatus(const NodeStatus& s);

    // The publisher thread's loop body: waits up to timeoutMs for
    // something to send, then sends the status (if any) and the oldest
    // events, in order, until the publisher refuses one or the outbox is
    // empty. Returns true if the publisher refused something (sleep a
    // little before calling again), false otherwise.
    bool pump(uint32_t timeoutMs);

    // Wakes pump() and makes it return at once from now on.
    void close();

    Stats stats() const;

private:
    struct Msg {
        uint16_t len;
        char     json[kMaxEventJson];
    };

    iPublisher&            pub_;
    Config                 cfg_;
    std::unique_ptr<Msg[]> box_;
    size_t                 head_ = 0;   // oldest
    size_t                 count_ = 0;
    char                   status_[kMaxStatusJson];
    size_t                 statusLen_ = 0;   // 0: none waiting
    char                   statusOut_[kMaxStatusJson];
    bool                   closed_ = false;
    mutable std::mutex     m_;
    std::condition_variable cv_;
    Stats                  st_;
};

}  // namespace vision
