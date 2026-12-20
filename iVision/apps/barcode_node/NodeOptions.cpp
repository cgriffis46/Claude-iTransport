#include "NodeOptions.h"

#include <cerrno>
#include <cstdlib>
#include <cstring>

namespace vision {

namespace {

bool toU32(const char* s, uint32_t lo, uint32_t hi, uint32_t& out) {
    if (s == nullptr || *s == '\0') return false;
    errno = 0;
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s, &end, 10);
    if (errno != 0 || *end != '\0' || s[0] == '-' || v < lo || v > hi) return false;
    out = static_cast<uint32_t>(v);
    return true;
}

bool toFloat(const char* s, float lo, float hi, float& out) {
    if (s == nullptr || *s == '\0') return false;
    errno = 0;
    char* end = nullptr;
    const float v = std::strtof(s, &end);
    if (errno != 0 || *end != '\0' || !(v >= lo && v <= hi)) return false;
    out = v;
    return true;
}

}  // namespace

bool validThingName(const std::string& s) {
    if (s.empty() || s.size() > 64) return false;
    for (char c : s) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ':' ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

const char* nodeUsage() {
    return "usage: barcode_node [options]\n"
           "camera (libcamera):\n"
           "  --camera <id>        libcamera's id (default: the first camera)\n"
           "  --width <px> --height <px> --fps <n>      default 1456x1088 at 60\n"
           "  --exposure-us <us>   fixed exposure (default automatic); keep blur under half a bar\n"
           "  --gain <x>           fixed analogue gain (default automatic)\n"
           "or still images:\n"
           "  --images <dir|file>  .pgm/.ppm files in name order; ends after the last unless --loop\n"
           "  --image-fps <n>      default 10\n"
           "decoding:\n"
           "  --formats <list>     1d, qr, databar, all or names (EAN-13,Code128,QRCode...); default 1d,qr\n"
           "  --fast               no tryHarder (about 3x faster, fewer reads of poor codes)\n"
           "  --mode continuous|triggered\n"
           "  --gone-ms <ms>       continuous: out of view this long before a code is new again (1000)\n"
           "  --window-ms <ms>     triggered: how long to look after a trigger (1000)\n"
           "  --codes <n>          triggered: codes that close the window early (1)\n"
           "  --trigger-stdin      each line on stdin is a trigger\n"
           "AWS IoT Core:\n"
           "  --mqtt-host <name>   the account's endpoint (or a.b.c.d)\n"
           "  --mqtt-port <n>      8883 (443 offers ALPN x-amzn-mqtt-ca)\n"
           "  --tls-name <name>    the name the broker's certificate must have (default: the host)\n"
           "  --ca <pem> --cert <pem> --key <pem>\n"
           "  --thing <name>       the thing's name: client id, dt/<thing>/barcode, dt/<thing>/status\n"
           "  --client-id <id>     if not the thing's name\n"
           "  --dns <a.b.c.d>      DNS server (default: /etc/resolv.conf's first IPv4 one)\n"
           "  --status-s <s>       a status message every s seconds (60; 0 none)\n"
           "  --outbox <n>         events kept while the broker can't be reached (256)\n"
           "  --no-mqtt            decode only (with --print)\n"
           "  --print              each event's JSON on stdout too\n"
           "a program choosing the reads (MicroPython, iMicroPython's barcode and re modules):\n"
           "  --script <file.mpy>  compiled with mpy-cross 1.24.1; only the reads it accepts go on\n"
           "  --script-heap <KB>   its heap (1024)\n"
           "  --regex-steps <n>    the most steps one regex match may take (100000)\n"
           "  --script-queue <n>   reads waiting for it; more are dropped (16)\n";
}

bool parseNodeOptions(int argc, char** argv, NodeOptions& o, std::string& error) {
    bool sawHost = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const char* v = (i + 1 < argc) ? argv[i + 1] : nullptr;
        auto need = [&](void) -> bool {
            if (v == nullptr) {
                error = a + " needs a value";
                return false;
            }
            ++i;
            return true;
        };
        auto bad = [&](void) -> bool {
            error = "bad value for " + a + ": " + v;
            return false;
        };
        uint32_t n = 0;
        if (a == "--help" || a == "-h") {
            error = "help";
            return false;
        } else if (a == "--camera") {
            if (!need()) return false;
            o.camera = v;
        } else if (a == "--width") {
            if (!need()) return false;
            if (!toU32(v, 64, 8192, n)) return bad();
            o.width = static_cast<uint16_t>(n);
        } else if (a == "--height") {
            if (!need()) return false;
            if (!toU32(v, 64, 8192, n)) return bad();
            o.height = static_cast<uint16_t>(n);
        } else if (a == "--fps") {
            if (!need()) return false;
            if (!toU32(v, 0, 1000, o.fps)) return bad();
        } else if (a == "--exposure-us") {
            if (!need()) return false;
            if (!toU32(v, 1, 10000000, o.exposureUs)) return bad();
        } else if (a == "--gain") {
            if (!need()) return false;
            if (!toFloat(v, 1.0f, 64.0f, o.gain)) return bad();
        } else if (a == "--images") {
            if (!need()) return false;
            o.images = v;
        } else if (a == "--image-fps") {
            if (!need()) return false;
            if (!toU32(v, 1, 1000, o.imageFps)) return bad();
        } else if (a == "--loop") {
            o.loop = true;
        } else if (a == "--formats") {
            if (!need()) return false;
            if (!parseFormatSet(v, o.formats) || o.formats == 0) return bad();
        } else if (a == "--fast") {
            o.tryHarder = false;
        } else if (a == "--mode") {
            if (!need()) return false;
            if (std::strcmp(v, "continuous") == 0)
                o.mode = BarcodeNode::Mode::Continuous;
            else if (std::strcmp(v, "triggered") == 0)
                o.mode = BarcodeNode::Mode::Triggered;
            else
                return bad();
        } else if (a == "--gone-ms") {
            if (!need()) return false;
            if (!toU32(v, 1, 3600000, o.goneMs)) return bad();
        } else if (a == "--window-ms") {
            if (!need()) return false;
            if (!toU32(v, 1, 600000, o.windowMs)) return bad();
        } else if (a == "--codes") {
            if (!need()) return false;
            if (!toU32(v, 1, BarcodeNode::kMaxReads, n)) return bad();
            o.codes = static_cast<uint8_t>(n);
        } else if (a == "--trigger-stdin") {
            o.triggerStdin = true;
        } else if (a == "--mqtt-host") {
            if (!need()) return false;
            o.host = v;
            sawHost = true;
        } else if (a == "--mqtt-port") {
            if (!need()) return false;
            if (!toU32(v, 1, 65535, n)) return bad();
            o.port = static_cast<uint16_t>(n);
        } else if (a == "--tls-name") {
            if (!need()) return false;
            o.tlsName = v;
        } else if (a == "--ca") {
            if (!need()) return false;
            o.ca = v;
        } else if (a == "--cert") {
            if (!need()) return false;
            o.cert = v;
        } else if (a == "--key") {
            if (!need()) return false;
            o.key = v;
        } else if (a == "--thing") {
            if (!need()) return false;
            o.thing = v;
        } else if (a == "--client-id") {
            if (!need()) return false;
            o.clientId = v;
        } else if (a == "--dns") {
            if (!need()) return false;
            o.dns = v;
        } else if (a == "--status-s") {
            if (!need()) return false;
            if (!toU32(v, 0, 86400, o.statusS)) return bad();
        } else if (a == "--outbox") {
            if (!need()) return false;
            if (!toU32(v, 1, 100000, o.outbox)) return bad();
        } else if (a == "--script") {
            if (!need()) return false;
            o.script = v;
        } else if (a == "--script-heap") {
            if (!need()) return false;
            if (!toU32(v, 64, 65536, o.scriptHeapKb)) return bad();
        } else if (a == "--regex-steps") {
            if (!need()) return false;
            if (!toU32(v, 1000, 100000000, o.regexSteps)) return bad();
        } else if (a == "--script-queue") {
            if (!need()) return false;
            if (!toU32(v, 1, 1024, o.scriptQueue)) return bad();
        } else if (a == "--no-mqtt") {
            o.mqtt = false;
        } else if (a == "--print") {
            o.print = true;
        } else {
            error = "unknown option " + a;
            return false;
        }
    }

    if (o.mode == BarcodeNode::Mode::Triggered && !o.triggerStdin) {
        error = "--mode triggered needs a trigger (--trigger-stdin)";
        return false;
    }
    if (o.mode == BarcodeNode::Mode::Continuous && o.triggerStdin) {
        error = "--trigger-stdin is for --mode triggered";
        return false;
    }
    if (!o.mqtt) {
        if (!o.print) {
            error = "--no-mqtt without --print would send the reads nowhere";
            return false;
        }
        return true;
    }
    if (!sawHost || o.host.empty()) {
        error = "--mqtt-host is needed (or --no-mqtt)";
        return false;
    }
    if (o.ca.empty() || o.cert.empty() || o.key.empty()) {
        error = "--ca, --cert and --key are needed: the broker and the node prove who they are";
        return false;
    }
    if (!validThingName(o.thing)) {
        error = "--thing must be 1..64 of a-z A-Z 0-9 : _ -";
        return false;
    }
    if (!o.clientId.empty() && !validThingName(o.clientId)) {
        error = "--client-id must be 1..64 of a-z A-Z 0-9 : _ -";
        return false;
    }
    return true;
}

}  // namespace vision
