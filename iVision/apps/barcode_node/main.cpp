// barcode_node: the vision node's program for a Raspberry Pi. Frames from
// libcamera (or still images), barcodes and QR codes read by ZXing-C++,
// each read sent as JSON to AWS IoT Core over MQTT with mutual TLS; the
// PLC (or anything else) takes it from there. Advisory only: nothing here
// may be part of a safety function.
//
//   camera thread -> FrameSlot (one frame, newest wins) -> main loop:
//     BarcodeNode (decoder, de-duplication, triggers) -> [ScriptFilter: a
//     customer's MicroPython program, its own thread, with --script] ->
//     MqttBarcodeSink
//     (an outbox) -> pump thread -> xMqttClient (its own thread) ->
//     MbedTlsClient -> SocketNetDevice (the OS's sockets) -> AWS IoT
//
// Topics: dt/<thing>/barcode (QoS 1, one message a read or a no-read) and
// dt/<thing>/status (QoS 0 every --status-s; the will, "offline", at QoS 1).
// The receiver drops repeats by (node, boot, seq): QoS 1 is at least once.
//
// Exit status: 0 stopped (SIGTERM/SIGINT, or the images played), 1 a
// failure to start, 2 a bad command line.
#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>

#include "BarcodeJson.h"
#include "BarcodeNode.h"
#include "FrameSlot.h"
#include "MpRunner.h"
#include "MqttBarcodeSink.h"
#include "NodeOptions.h"
#include "PnmFileCamera.h"
#include "PnmImage.h"
#include "ScriptFilter.h"
#include "ZXingDecoder.h"

#include "LinuxRtos.h"
#include "MbedTlsClient.h"
#include "SocketNetDevice.h"
#include "xEthernet.h"
#include "xMqttClient.h"

#if defined(VISION_HAVE_LIBCAMERA)
#include "LibcameraCamera.h"
#endif

using namespace vision;

namespace {

std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

uint32_t monoMs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint32_t>(static_cast<uint64_t>(t.tv_sec) * 1000u + static_cast<uint64_t>(t.tv_nsec) / 1000000u);
}

uint64_t monoUs(void*) {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000u + static_cast<uint64_t>(t.tv_nsec) / 1000u;
}

// The wall clock, or 0 while it can't be right (before 2025: a Pi without
// its RTC battery boots in 1970 until NTP sets it).
uint64_t utcMs(void*) {
    timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    const uint64_t ms = static_cast<uint64_t>(t.tv_sec) * 1000u + static_cast<uint64_t>(t.tv_nsec) / 1000000u;
    return ms < 1735689600000ull ? 0 : ms;
}

std::mutex g_logMutex;
void logf(const char* fmt, ...) {
    std::lock_guard<std::mutex> lk(g_logMutex);
    char when[25];
    const uint64_t u = utcMs(nullptr);
    if (u != 0)
        formatUtcMs(u, when);
    else
        std::snprintf(when, sizeof when, "+%u ms", monoMs());
    std::fprintf(stderr, "%s ", when);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}

bool readBytes(const std::string& path, std::string& out, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = path + ": " + std::strerror(errno);
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool readFile(const std::string& path, std::string& out, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        err = path + ": " + std::strerror(errno);
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    if (out.find("-----BEGIN") == std::string::npos) {
        err = path + ": not a PEM file";
        return false;
    }
    return true;
}

// The first IPv4 name server in /etc/resolv.conf.
bool resolvConfDns(IpAddress& out) {
    std::ifstream f("/etc/resolv.conf");
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream ls(line);
        std::string kw, addr;
        if (ls >> kw >> addr && kw == "nameserver" && IpAddress::parse(addr.c_str(), out)) return true;
    }
    return false;
}

// The OS owns the interface; SocketNetDevice only wants an address to
// report. The first up, non-loopback IPv4 address, else 127.0.0.1.
IpAddress hostAddress() {
    IpAddress best(127, 0, 0, 1);
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return best;
    for (ifaddrs* a = list; a != nullptr; a = a->ifa_next) {
        if (a->ifa_addr == nullptr || a->ifa_addr->sa_family != AF_INET) continue;
        if (!(a->ifa_flags & IFF_UP) || (a->ifa_flags & IFF_LOOPBACK)) continue;
        const uint32_t v = ntohl(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr.s_addr);
        best = IpAddress(static_cast<uint8_t>(v >> 24), static_cast<uint8_t>(v >> 16), static_cast<uint8_t>(v >> 8),
                         static_cast<uint8_t>(v));
        break;
    }
    freeifaddrs(list);
    return best;
}

// xMqttClient as the sink's publisher. QoS 1: kept by the client (and
// resent across reconnects) without waiting for the broker's ack; false
// while its four slots are all waiting, so the rest stays in the outbox.
class XMqttPublisher : public iPublisher {
public:
    explicit XMqttPublisher(xMqttClient& c) : c_(c) {}
    bool publish(const char* topic, const void* data, size_t len, uint8_t qos) override {
        return c_.publish(topic, data, len, qos, false, 0);
    }

private:
    xMqttClient& c_;
};

// --no-mqtt: nowhere to send; --print shows the events.
class NullPublisher : public iPublisher {
public:
    bool publish(const char*, const void*, size_t, uint8_t) override { return true; }
};

// Prints each event's JSON (one line, stdout), then passes it on.
class PrintingSink : public iBarcodeSink {
public:
    PrintingSink(iBarcodeSink& next, const NodeIdentity& id) : next_(next), id_(id) {}
    void onEvent(const BarcodeEvent& e) override {
        const size_t n = encodeEventJson(e, id_, buf_, sizeof buf_);
        if (n > 0) {
            std::fwrite(buf_, 1, n, stdout);
            std::fputc('\n', stdout);
            std::fflush(stdout);
        }
        next_.onEvent(e);
    }

private:
    iBarcodeSink&       next_;
    const NodeIdentity& id_;
    char                buf_[kMaxEventJson];
};

// Triggers from stdin, handed over one deep: a second line before the main
// loop has taken the first replaces it (the node closes an open window
// with a NoRead when the next trigger comes anyway).
std::atomic<bool>     g_trigger{false};
std::atomic<uint32_t> g_triggerMs{0};

void readTriggers() {
    std::string line;
    while (!g_stop && std::getline(std::cin, line)) {
        g_triggerMs = monoMs();
        g_trigger = true;
    }
}

// The largest image in a folder (or the one file), so the slot fits them.
bool imageSize(const std::string& path, uint16_t& w, uint16_t& h, std::string& err) {
    w = h = 0;
    std::vector<std::string> files;
    struct stat st;
    if (::stat(path.c_str(), &st) != 0) {
        err = path + ": " + std::strerror(errno);
        return false;
    }
    PnmImage img;
    if (S_ISDIR(st.st_mode)) {
        // Read the folder ourselves: the same rule as PnmFileCamera (.pgm/.ppm).
        DIR* d = opendir(path.c_str());
        if (d == nullptr) {
            err = path + ": " + std::strerror(errno);
            return false;
        }
        while (dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 4 && (n.compare(n.size() - 4, 4, ".pgm") == 0 || n.compare(n.size() - 4, 4, ".ppm") == 0))
                files.push_back(path + "/" + n);
        }
        closedir(d);
    } else {
        files.push_back(path);
    }
    for (const auto& f : files) {
        if (!img.load(f, &err)) return false;
        if (img.width > w) w = img.width;
        if (img.height > h) h = img.height;
    }
    if (w == 0) {
        err = path + ": no .pgm or .ppm files";
        return false;
    }
    return true;
}

// --script: the program in a thread of its own on iMicroPython's Runner,
// fed by the ScriptFilter. Its print() goes to the log a line at a time.
class ScriptHost {
public:
    ScriptHost(ScriptFilter& filter, const std::string& mpy, uint32_t heapKb, uint32_t regexSteps)
        : filter_(filter), mpy_(mpy), heapBytes_(size_t(heapKb) * 1024u),
          heap_(new uint64_t[heapBytes_ / sizeof(uint64_t)]) {
        cfg_.ctx = this;
        cfg_.codes = &filter_;
        cfg_.regexMaxSteps = regexSteps;
        cfg_.nowMs = [](void*) -> uint32_t { return monoMs(); };
        cfg_.sleepMs = [](void* ctx, uint32_t ms) {
            ScriptHost* h = static_cast<ScriptHost*>(ctx);
            std::unique_lock<std::mutex> lk(h->m_);
            h->cv_.wait_for(lk, std::chrono::milliseconds(ms), [h] { return h->woken_; });
            h->woken_ = false;
        };
        cfg_.wake = [](void* ctx) {
            ScriptHost* h = static_cast<ScriptHost*>(ctx);
            std::lock_guard<std::mutex> lk(h->m_);
            h->woken_ = true;
            h->cv_.notify_all();
        };
        cfg_.print = [](void* ctx, const char* s, size_t n) { static_cast<ScriptHost*>(ctx)->print(s, n); };
        cfg_.fatal = [](void*, const char* what) {
            logf("script: %s", what);
            std::abort();
        };
        runner_.reset(new upy::Runner(cfg_));
    }

    ~ScriptHost() { stop(); }

    void start() {
        filter_.setOpen(true);   // before it runs: nothing read meanwhile is lost
        state_ = "running";
        t_ = std::thread([this] {
            // An 8 MB thread stack (glibc's default); MicroPython may use 1 MB of it.
            const upy::Result r = runner_->run(reinterpret_cast<const uint8_t*>(mpy_.data()), mpy_.size(),
                                               heap_.get(), heapBytes_, __builtin_frame_address(0), 1024 * 1024);
            filter_.setOpen(false);
            flush();
            state_ = r == upy::Result::Done || r == upy::Result::Stopped ? "ended" : "failed";
            if (r != upy::Result::Stopped)
                logf("script %s: %s; reads are dropped until the node restarts", upy::resultName(r),
                     r == upy::Result::Done ? "it returned" : runner_->lastError());
        });
    }

    void stop() {
        if (!t_.joinable()) return;
        runner_->requestStop();
        filter_.wake();
        t_.join();
    }

    const char* state() const { return state_.load(); }

private:
    void print(const char* s, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            if (s[i] == '\n') {
                flush();
            } else if (s[i] != '\r' && line_.size() < 1024) {
                line_ += s[i];
            }
        }
    }
    void flush() {
        if (!line_.empty()) logf("script: %s", line_.c_str());
        line_.clear();
    }

    ScriptFilter&               filter_;
    std::string                 mpy_;
    size_t                      heapBytes_;
    std::unique_ptr<uint64_t[]> heap_;
    upy::Config                 cfg_;
    std::unique_ptr<upy::Runner> runner_;
    std::thread                 t_;
    std::atomic<const char*>    state_{"not started"};
    std::string                 line_;   // the program's thread only
    std::mutex                  m_;
    std::condition_variable     cv_;
    bool                        woken_ = false;
};

const char* modeName(BarcodeNode::Mode m) { return m == BarcodeNode::Mode::Triggered ? "triggered" : "continuous"; }

}  // namespace

int main(int argc, char** argv) {
    NodeOptions opt;
    std::string err;
    if (!parseNodeOptions(argc, argv, opt, err)) {
        if (err == "help") {
            std::fputs(nodeUsage(), stdout);
            return 0;
        }
        std::fprintf(stderr, "barcode_node: %s\n\n%s", err.c_str(), nodeUsage());
        return 2;
    }

    std::signal(SIGTERM, onSignal);
    std::signal(SIGINT, onSignal);
    std::signal(SIGPIPE, SIG_IGN);

    // Who this is: the thing, and a number for this start, so a receiver
    // can tell a restart's seq 1 from the last one's.
    const std::string thing = opt.mqtt ? opt.thing : (opt.thing.empty() ? "local" : opt.thing);
    uint32_t boot = 0;
    if (getrandom(&boot, sizeof boot, 0) != static_cast<ssize_t>(sizeof boot)) boot = monoMs() ^ static_cast<uint32_t>(getpid());
    NodeIdentity id;
    id.node = thing.c_str();
    id.boot = boot;
    const std::string readTopic = "dt/" + thing + "/barcode";
    const std::string statusTopic = "dt/" + thing + "/status";

    // ---- the decoder and the frame hand-over ----
    ZXingDecoder::Config zc;
    zc.formats = opt.formats;
    zc.tryHarder = opt.tryHarder;
    ZXingDecoder decoder(zc);

    uint16_t slotW = opt.width, slotH = opt.height;
    if (!opt.images.empty() && !imageSize(opt.images, slotW, slotH, err)) {
        std::fprintf(stderr, "barcode_node: %s\n", err.c_str());
        return 1;
    }
    FrameSlot slot(slotW, slotH);

    // ---- the customer's program, read before anything connects ----
    std::string scriptMpy;
    if (!opt.script.empty()) {
        if (!readBytes(opt.script, scriptMpy, err)) {
            std::fprintf(stderr, "barcode_node: %s\n", err.c_str());
            return 1;
        }
        // mpy-cross 1.24.1 writes 'M', version 6.
        if (scriptMpy.size() < 4 || scriptMpy[0] != 'M' || scriptMpy[1] != 6) {
            std::fprintf(stderr, "barcode_node: %s isn't a .mpy for MicroPython 1.24 (compile it with "
                                 "mpy-cross 1.24.1)\n", opt.script.c_str());
            return 1;
        }
    }

    // ---- MQTT and TLS ----
    std::string caPem, certPem, keyPem;
    std::unique_ptr<SocketNetDevice> dev;
    std::unique_ptr<xEthernet>       eth;
    std::unique_ptr<MbedTlsClient>   tls;
    std::unique_ptr<xMqttClient>     mqtt;
    std::unique_ptr<iPublisher>      pub;
    std::thread                      netThread, mqttThread;
    std::atomic<bool>                netQuit{false};
    static char                      willJson[kMaxStatusJson];
    const std::string tlsName = opt.tlsName.empty() ? opt.host : opt.tlsName;
    const std::string clientId = opt.clientId.empty() ? thing : opt.clientId;
    static const char* const kAlpn443[] = {"x-amzn-mqtt-ca", nullptr};

    if (opt.mqtt) {
        if (!readFile(opt.ca, caPem, err) || !readFile(opt.cert, certPem, err) || !readFile(opt.key, keyPem, err)) {
            std::fprintf(stderr, "barcode_node: %s\n", err.c_str());
            return 1;
        }
        struct stat ks;
        if (::stat(opt.key.c_str(), &ks) == 0 && (ks.st_mode & 0077) != 0)
            logf("warning: %s can be read by others than its owner (chmod 600 it)", opt.key.c_str());

        IpAddress dns;
        if (!opt.dns.empty()) {
            if (!IpAddress::parse(opt.dns.c_str(), dns)) {
                std::fprintf(stderr, "barcode_node: bad --dns %s\n", opt.dns.c_str());
                return 2;
            }
        } else if (!resolvConfDns(dns)) {
            logf("no IPv4 name server in /etc/resolv.conf: give --dns, or --mqtt-host as an address");
        }

        dev.reset(new SocketNetDevice());
        xNetInterface::Config ncfg;
        ncfg.maxSockets = 1;
        ncfg.ntpIntervalMs = 0;   // the OS keeps the time
        ncfg.rxBufBytes = 4096;
        ncfg.txBufBytes = 8192;
        eth.reset(new xEthernet(*dev, ncfg));
        NetConfig net;
        net.mac = MacAddress(0x02, 0, 0, 0, 0, 1);   // not used by the OS's stack
        net.ip = hostAddress();
        net.subnet = IpAddress(255, 0, 0, 0);
        net.dns = dns;
        if (!eth->begin(net)) {
            std::fprintf(stderr, "barcode_node: the network interface didn't start\n");
            return 1;
        }
        netThread = std::thread([&] {
            while (!netQuit) eth->service(20);
        });

        MbedTlsClient::Config tc;
        tc.caPem = caPem.c_str();
        tc.serverName = tlsName.c_str();
        tc.certPem = certPem.c_str();
        tc.keyPem = keyPem.c_str();
        tc.alpn = opt.port == 443 ? kAlpn443 : nullptr;   // AWS IoT's MQTT on 443 (general knowledge)
        tc.personalization = "iVision barcode_node";
        tls.reset(new MbedTlsClient(tc));
        if (!tls->begin()) {
            std::fprintf(stderr, "barcode_node: TLS set-up failed (mbedTLS -0x%04x): check the PEM files\n",
                         static_cast<unsigned>(-tls->error()));
            netQuit = true;
            netThread.join();
            return 1;
        }

        NodeStatus off;
        off.state = "offline";
        const size_t willLen = encodeStatusJson(off, id, willJson, sizeof willJson);

        xMqttClient::Config mc;
        mc.host = opt.host.c_str();
        mc.port = opt.port;
        mc.session.clientId = clientId.c_str();
        mc.session.keepAliveSec = 60;
        mc.session.willTopic = statusTopic.c_str();
        mc.session.willPayload = reinterpret_cast<const uint8_t*>(willJson);
        mc.session.willLen = willLen;
        mc.session.willQos = 1;
        mc.maxPacket = kMaxEventJson + 512;   // an event, its topic and the header
        mc.inFlightBytes = MqttClient::kMaxInFlight * mc.maxPacket;
        mc.inboxBytes = 1024;                 // nothing is subscribed
        mc.tls = tls.get();
        mqtt.reset(new xMqttClient(*eth, mc));
        if (!mqtt->begin()) {
            std::fprintf(stderr, "barcode_node: MQTT set-up failed (heap)\n");
            netQuit = true;
            netThread.join();
            return 1;
        }
        mqttThread = std::thread([&] { mqtt->run(); });
        pub.reset(new XMqttPublisher(*mqtt));
        logf("MQTT to %s:%u as %s (TLS name %s), topics %s and %s", opt.host.c_str(), opt.port, clientId.c_str(),
             tlsName.c_str(), readTopic.c_str(), statusTopic.c_str());
    } else {
        pub.reset(new NullPublisher());
    }

    // ---- the sink and the node ----
    MqttBarcodeSink::Config sc;
    sc.readTopic = readTopic.c_str();
    sc.statusTopic = opt.statusS > 0 ? statusTopic.c_str() : nullptr;
    sc.id = id;
    sc.qos = 1;
    sc.outboxEvents = opt.outbox;
    MqttBarcodeSink sink(*pub, sc);
    PrintingSink printer(sink, id);
    iBarcodeSink& out = opt.print ? static_cast<iBarcodeSink&>(printer) : static_cast<iBarcodeSink&>(sink);
    ScriptFilter::Config fc;
    fc.queueEvents = opt.scriptQueue;
    ScriptFilter filter(out, fc);
    std::unique_ptr<ScriptHost> script;
    if (!scriptMpy.empty()) {
        script.reset(new ScriptHost(filter, scriptMpy, opt.scriptHeapKb, opt.regexSteps));
        script->start();
        logf("script %s: only the reads it accepts go on", opt.script.c_str());
    }
    iBarcodeSink& first = script ? static_cast<iBarcodeSink&>(filter) : out;

    BarcodeNode::Config nc;
    nc.mode = opt.mode;
    nc.goneMs = opt.goneMs;
    nc.windowMs = opt.windowMs;
    nc.codesPerTrigger = opt.codes;
    nc.clock.utcMs = utcMs;
    nc.clock.monoUs = monoUs;
    BarcodeNode node(decoder, first, nc);

    std::thread pumpThread([&] {
        while (!g_stop) {
            if (sink.pump(200)) std::this_thread::sleep_for(std::chrono::milliseconds(50));   // refused: not now
        }
    });

    // ---- the camera ----
    std::unique_ptr<iCamera> camera;
    PnmFileCamera*           files = nullptr;
    if (!opt.images.empty()) {
        PnmFileCamera::Config cc;
        cc.path = opt.images;
        cc.fps = opt.imageFps;
        cc.loop = opt.loop;
        cc.nowMs = monoMs;
        files = new PnmFileCamera(cc);
        camera.reset(files);
    } else {
#if defined(VISION_HAVE_LIBCAMERA)
        LibcameraCamera::Config cc;
        cc.cameraId = opt.camera;
        cc.width = opt.width;
        cc.height = opt.height;
        cc.fps = opt.fps;
        cc.exposureUs = opt.exposureUs;
        cc.gain = opt.gain;
        camera.reset(new LibcameraCamera(cc));
#else
        std::fprintf(stderr, "barcode_node: built without libcamera: use --images\n");
        g_stop = true;
#endif
    }

    int status = 0;
    const uint32_t start = monoMs();
    node.begin(start);
    if (camera && !camera->start(slot)) {
        logf("camera: %s", camera->error());
        status = 1;
        g_stop = true;
    } else if (camera) {
        logf("reading %s, mode %s, %s", opt.images.empty() ? "the camera" : opt.images.c_str(), modeName(opt.mode),
             opt.tryHarder ? "tryHarder" : "fast");
    }

    std::thread triggerThread;
    if (opt.triggerStdin) {
        triggerThread = std::thread(readTriggers);
        triggerThread.detach();   // std::getline can't be interrupted; it ends with the process
    }

    // ---- the main loop: one frame at a time, newest first ----
    auto makeStatus = [&](const char* state) {
        NodeStatus s;
        s.state = state;
        s.utcMs = utcMs(nullptr);
        s.uptimeS = (monoMs() - start) / 1000u;
        s.mode = modeName(opt.mode);
        const CameraStats cs = camera ? camera->stats() : CameraStats();
        s.camera = !camera ? "failed" : node.cameraStale() ? "stale" : (cs.errors > 0 ? "errors" : "ok");
        const BarcodeNode::Stats& ns = node.stats();
        s.frames = ns.frames;
        s.dropped = slot.stats().dropped;
        s.reads = ns.reads;
        s.noReads = ns.noReads;
        s.triggers = ns.triggers;
        s.overlaps = ns.overlaps;
        s.decodeUsMax = ns.decodeUsMax;
        const MqttBarcodeSink::Stats ss = sink.stats();
        s.outbox = ss.outbox;
        s.lost = ss.lost;
        if (script) {
            const ScriptFilter::Stats fs = filter.stats();
            s.script = script->state();
            s.scriptAccepted = fs.accepted;
            s.scriptDropped = fs.dropped + fs.closed;
        }
        return s;
    };

    uint32_t lastStatus = start;
    bool     wasConnected = false;
    uint32_t lastTlsFailures = 0;
    bool     staleSaid = false;
    if (opt.statusS > 0) sink.setStatus(makeStatus("online"));
    while (!g_stop) {
        Frame f;
        const uint32_t now0 = monoMs();
        if (g_trigger.exchange(false)) node.trigger(g_triggerMs.load(), now0);
        if (slot.take(f, 50)) node.onFrame(f, monoMs());
        const uint32_t now = monoMs();
        node.main(now);

        if (node.cameraStale() != staleSaid) {
            staleSaid = node.cameraStale();
            logf(staleSaid ? "camera: no frames" : "camera: frames again");
        }
        if (mqtt) {
            const bool c = mqtt->connected();
            if (c != wasConnected) {
                wasConnected = c;
                logf(c ? "MQTT connected" : "MQTT not connected");
            }
            const uint32_t tf = mqtt->stats().tlsFailures;
            if (tf != lastTlsFailures) {
                lastTlsFailures = tf;
                logf("TLS handshake failed (mbedTLS -0x%04x, certificate flags 0x%x)",
                     static_cast<unsigned>(-tls->error()), tls->verifyFlags());
            }
        }
        if (opt.statusS > 0 && now - lastStatus >= opt.statusS * 1000u) {
            lastStatus = now;
            sink.setStatus(makeStatus("online"));
        }
        if (files != nullptr && files->finished()) {
            // Every image played: let the last frame through the node, then stop.
            Frame last;
            if (slot.take(last, 100)) {
                node.onFrame(last, monoMs());
                continue;
            }
            node.main(monoMs() + opt.goneMs + opt.windowMs);   // close a triggered window
            // The program gets through what it was given (a few seconds at most).
            if (script) {
                const uint32_t until = monoMs() + 5000;
                while (filter.isOpen() && !filter.idle() && static_cast<int32_t>(monoMs() - until) < 0)
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            break;
        }
    }

    // ---- stopping ----
    if (camera) camera->stop();
    slot.close();
    if (script) {
        script->stop();   // before the sink: the program's thread sends to it
        const ScriptFilter::Stats fs = filter.stats();
        logf("script: %u reads in, %u accepted, %u dropped", fs.reads, fs.accepted, fs.dropped + fs.closed);
    }
    if (mqtt) {
        // Everything queued goes out first (a few seconds at most), then the
        // last status at QoS 1, waited for: the broker has the events before it.
        const uint32_t until = monoMs() + 10000;
        while (sink.stats().outbox > 0 && static_cast<int32_t>(monoMs() - until) < 0) {
            if (g_stop && files == nullptr) break;   // a signal: don't hold up the stop for long
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        // The pump thread may still hold an event; ask it to finish.
        const bool interrupted = g_stop.load();
        g_stop = true;
        sink.close();
        pumpThread.join();
        char last[kMaxStatusJson];
        const NodeStatus s = makeStatus("offline");
        const size_t n = encodeStatusJson(s, id, last, sizeof last);
        if (!mqtt->publish(statusTopic.c_str(), last, n, 1, false, 5000))
            logf("the last status wasn't acknowledged: events after the last acknowledged one may be lost");
        const MqttBarcodeSink::Stats ss = sink.stats();
        logf("%s: %u reads, %u no-reads, %u events published, %u waiting, %u lost", interrupted ? "stopped" : "done",
             node.stats().reads, node.stats().noReads, ss.published, ss.outbox, ss.lost);
        mqtt->stop();   // a DISCONNECT: the will isn't published
        mqttThread.join();
        netQuit = true;
        netThread.join();
    } else {
        g_stop = true;
        sink.close();
        pumpThread.join();
        logf("done: %u reads, %u no-reads", node.stats().reads, node.stats().noReads);
    }
    return status;
}
