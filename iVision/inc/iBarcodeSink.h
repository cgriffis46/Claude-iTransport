#pragma once
#include <cstdint>
#include "VisionTypes.h"

namespace vision {

enum class EventType : uint8_t {
    Read,     // a barcode was read
    NoRead,   // a trigger's window closed with nothing read
};

// What the node reports. Every event has its own seq (from 1, counting
// every event since the node started), so a receiver given the same
// message twice (MQTT QoS 1 delivers at least once) can drop the copy by
// (node, boot, seq).
struct BarcodeEvent {
    EventType type = EventType::Read;
    uint32_t  seq = 0;
    uint32_t  trigger = 0;    // the trigger's number (from 1); 0 in continuous mode
    uint32_t  frameSeq = 0;   // the camera's frame the code was read in (Read)
    uint32_t  tMs = 0;        // when: the frame's time (Read) or the trigger's (NoRead), node clock
    uint64_t  utcMs = 0;      // the same moment in Unix ms; 0 when the node has no wall clock
    uint32_t  decodeUs = 0;   // how long the decoder took on that frame (Read)
    uint16_t  frames = 0;     // frames decoded since the trigger, this one included (triggered mode)
    BarcodeRead read;         // Read only
};

// Where events go. Called on the node's thread; must not block for long
// (MqttBarcodeSink queues and returns).
class iBarcodeSink {
public:
    virtual ~iBarcodeSink() = default;
    virtual void onEvent(const BarcodeEvent& e) = 0;
};

}  // namespace vision
