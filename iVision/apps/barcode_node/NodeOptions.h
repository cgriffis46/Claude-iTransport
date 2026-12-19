// barcode_node's command line. Parsed and checked here, apart from main(),
// so a mistake is found before anything starts (exit status 2).
#pragma once
#include <cstdint>
#include <string>
#include "BarcodeNode.h"
#include "VisionTypes.h"

namespace vision {

struct NodeOptions {
    // The camera: libcamera's, or still images for the bench.
    std::string camera;             // libcamera's id; "" the first camera
    uint16_t    width = 1456;       // the Global Shutter Camera's full size
    uint16_t    height = 1088;
    uint32_t    fps = 60;
    uint32_t    exposureUs = 0;     // 0: automatic
    float       gain = 0;           // 0: automatic
    std::string images;             // a folder of .pgm/.ppm, or one file: no camera
    uint32_t    imageFps = 10;
    bool        loop = false;       // play the images again and again

    // Decoding.
    FormatSet         formats = kLinearFormats | kQrFormats;
    bool              tryHarder = true;
    BarcodeNode::Mode mode = BarcodeNode::Mode::Continuous;
    uint32_t          windowMs = 1000;
    uint32_t          goneMs = 1000;
    uint8_t           codes = 1;        // triggered: codes that close a window
    bool              triggerStdin = false;   // a line on stdin is a trigger

    // AWS IoT Core (or any MQTT broker over TLS).
    bool        mqtt = true;        // --no-mqtt: decode and print only
    std::string host;               // the account's endpoint (xxxx-ats.iot.<region>.amazonaws.com)
    uint16_t    port = 8883;
    std::string tlsName;            // the name checked in the broker's certificate; host if empty
    std::string ca, cert, key;      // PEM files
    std::string thing;              // the thing's name: the client id and the topics' middle
    std::string clientId;           // if not the thing's name
    std::string dns;                // the DNS server; else /etc/resolv.conf's first IPv4 one
    uint32_t    statusS = 60;       // a status message this often (0: none but online/offline)
    uint32_t    outbox = 256;       // events kept while the broker can't be reached

    bool print = false;             // each event's JSON on stdout too

    // A customer's program choosing which reads go on (ScriptFilter).
    std::string script;             // a .mpy (mpy-cross 1.24.1); "" none: every read goes on
    uint32_t    scriptHeapKb = 1024;
    uint32_t    regexSteps = 100000;   // the most one regex match may take
    uint32_t    scriptQueue = 16;      // reads waiting for the program
};

// Fills `out` from argv. false: `error` says why (or "help" for --help).
bool parseNodeOptions(int argc, char** argv, NodeOptions& out, std::string& error);

const char* nodeUsage();

// AWS IoT's thing names: 1..128 of [a-zA-Z0-9:_-] (general knowledge of
// AWS's documentation). Held to 64 here so a topic stays short; MQTT
// wildcards (+ #) and '/' can't get into a topic through it.
bool validThingName(const std::string& s);

}  // namespace vision
