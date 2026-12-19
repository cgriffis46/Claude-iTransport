// iVision's core on the PC: BarcodeFilter, BarcodeNode (both modes, with a
// scripted decoder), BarcodeJson (checked against Python's json module
// when python3 is there), FrameSlot and MqttBarcodeSink (threads), and the
// PNM file camera, and the decode bench's parts (placeScaled, DecodeBench,
// PnmImage::parse).
//
//   g++ -std=c++17 -Wall -Wextra -pthread -IiVision/inc iVision/test/vision_core_test.cpp iVision/src/*.cpp
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>
#include <unistd.h>
#include "BarcodeFilter.h"
#include "BarcodeJson.h"
#include "BarcodeNode.h"
#include "DecodeBench.h"
#include "ImageScale.h"
#include "FrameSlot.h"
#include "MqttBarcodeSink.h"
#include "PnmFileCamera.h"
#include "PnmImage.h"

using namespace vision;

static int g_fail = 0, g_pass = 0;
static void check(bool ok, const char* what) {
    if (ok) {
        ++g_pass;
    } else {
        ++g_fail;
        std::printf("  FAIL: %s\n", what);
    }
}

static BarcodeRead code(BarcodeFormat f, const char* text) {
    BarcodeRead r;
    r.format = f;
    r.setText(text, std::strlen(text));
    return r;
}

// --- a decoder that reads a script: the frame's first pixel picks the entry ---
struct ScriptDecoder : iBarcodeDecoder {
    std::vector<std::vector<BarcodeRead>> script;   // script[pixel] = codes in that frame
    uint32_t calls = 0;
    size_t decode(const GrayImage& img, BarcodeRead* out, size_t max) override {
        ++calls;
        const size_t k = img.data[0];
        if (k >= script.size()) return 0;
        size_t n = 0;
        for (const BarcodeRead& r : script[k]) {
            if (n == max) break;
            out[n++] = r;
        }
        return n;
    }
};

struct RecordingSink : iBarcodeSink {
    std::vector<BarcodeEvent> events;
    void onEvent(const BarcodeEvent& e) override { events.push_back(e); }
};

// A one-pixel frame whose pixel selects the script entry.
struct FakeFrame {
    uint8_t px = 0;
    Frame   f;
    FakeFrame(uint8_t entry, uint32_t seq, uint32_t tMs) {
        px = entry;
        f.img.data = &px;
        f.img.width = f.img.height = 1;
        f.img.stride = 1;
        f.seq = seq;
        f.tMs = tMs;
    }
};

static uint64_t g_utc = 0;
static uint64_t fakeUtc(void*) { return g_utc; }
static uint64_t g_us = 0;
static uint64_t fakeUs(void*) { return g_us += 1500; }

// ---------------------------------------------------------------------------
static void testFilter() {
    std::printf("BarcodeFilter\n");
    BarcodeFilter f;
    const BarcodeRead a = code(BarcodeFormat::EAN13, "4006381333931");
    const BarcodeRead a2 = code(BarcodeFormat::Code128, "4006381333931");
    check(f.seen(a, 1000, 500), "first sight is new");
    check(!f.seen(a, 1100, 500), "seen again inside goneMs: not new");
    check(!f.seen(a, 1599, 500), "still in view (refreshed at 1100)");
    check(f.seen(a2, 1600, 500), "same text, other format: new");
    check(f.seen(a, 2099, 500), "out of view for 500 ms: new again");
    check(f.inView(2099, 500) == 2, "two codes in view");

    // Wrap of the ms counter.
    BarcodeFilter w;
    check(w.seen(a, 0xFFFFFF00u, 500), "new before the wrap");
    check(!w.seen(a, 0x00000010u, 500), "still in view across the wrap (272 ms later)");
    check(w.seen(a, 0x00000300u, 500), "gone 752 ms after, across the wrap");

    // Full table: the oldest goes.
    BarcodeFilter full;
    char buf[16];
    for (int i = 0; i < 17; ++i) {
        std::snprintf(buf, sizeof buf, "C%02d", i);
        full.seen(code(BarcodeFormat::Code39, buf), 100 + i, 100000);
    }
    check(full.seen(code(BarcodeFormat::Code39, "C00"), 200, 100000), "the oldest was forgotten when full");
    check(!full.seen(code(BarcodeFormat::Code39, "C16"), 201, 100000), "the newest is remembered");
    check(BarcodeFilter::hash("a", 1) == 0xaf63dc4c8601ec8cull, "FNV-1a 64 of \"a\" (published value)");
}

// ---------------------------------------------------------------------------
static void testContinuous() {
    std::printf("BarcodeNode, continuous\n");
    ScriptDecoder dec;
    dec.script = {{}, {code(BarcodeFormat::EAN13, "4006381333931")},
                  {code(BarcodeFormat::EAN13, "4006381333931"), code(BarcodeFormat::QRCode, "https://example.com/x")}};
    RecordingSink sink;
    BarcodeNode::Config cfg;
    cfg.goneMs = 300;
    cfg.frameTimeoutMs = 500;
    cfg.clock.utcMs = fakeUtc;
    cfg.clock.monoUs = fakeUs;
    BarcodeNode node(dec, sink, cfg);
    node.begin(1000);
    g_utc = 1797508496789ull;

    uint32_t t = 1000, seq = 0;
    for (int i = 0; i < 5; ++i, t += 33) {
        FakeFrame fr(1, seq++, t - 20);
        node.onFrame(fr.f, t);
        node.main(t);
    }
    check(sink.events.size() == 1, "a code in view for 5 frames is reported once");
    if (!sink.events.empty()) {
        const BarcodeEvent& e = sink.events[0];
        check(e.type == EventType::Read && e.seq == 1 && e.trigger == 0, "a Read, seq 1, no trigger");
        check(std::strcmp(e.read.text, "4006381333931") == 0 && e.read.format == BarcodeFormat::EAN13, "its text");
        check(e.frameSeq == 0 && e.tMs == 980, "the frame it was read in");
        check(e.utcMs == 1797508496789ull - 20, "utc is the frame's time (20 ms before now)");
        check(e.decodeUs == 1500, "decode time from the clock");
    }
    check(node.stats().repeats == 4, "four repeats not sent");

    // Two codes in a frame: the new one is reported, the old not again.
    FakeFrame two(2, seq++, t);
    node.onFrame(two.f, t);
    check(sink.events.size() == 2 && sink.events[1].read.format == BarcodeFormat::QRCode, "the QR code joins");
    check(sink.events.size() == 2 && sink.events[1].seq == 2, "seq 2");

    // Out of view, then back.
    t += 400;
    FakeFrame none(0, seq++, t);
    node.onFrame(none.f, t);
    t += 33;
    FakeFrame back(1, seq++, t);
    node.onFrame(back.f, t);
    check(sink.events.size() == 3 && std::strcmp(sink.events[2].read.text, "4006381333931") == 0,
          "back in view after goneMs: reported again");

    // The camera check.
    node.main(t + 499);
    check(!node.cameraStale(), "not stale 499 ms after a frame");
    node.main(t + 500);
    check(node.cameraStale() && node.stats().staleEvents == 1, "stale at frameTimeoutMs");
    node.main(t + 900);
    check(node.stats().staleEvents == 1, "counted once");
    FakeFrame again(0, seq++, t + 950);
    node.onFrame(again.f, t + 950);
    check(!node.cameraStale(), "a frame clears it");
    node.trigger(t, t);
    check(node.stats().triggers == 0 && !node.armed(), "triggers ignored in continuous mode");

    // No wall clock: utc 0.
    g_utc = 0;
    t += 2000;
    FakeFrame nu(2, seq++, t);
    node.onFrame(nu.f, t);
    check(!sink.events.empty() && sink.events.back().utcMs == 0, "utc 0 while the clock is unknown");
}

// ---------------------------------------------------------------------------
static void testTriggered() {
    std::printf("BarcodeNode, triggered\n");
    ScriptDecoder dec;
    dec.script = {{}, {code(BarcodeFormat::Code128, "BOX-0001")}, {code(BarcodeFormat::Code128, "BOX-0002")},
                  {code(BarcodeFormat::Code128, "BOX-0001"), code(BarcodeFormat::QRCode, "LOT 7")}};
    RecordingSink sink;
    BarcodeNode::Config cfg;
    cfg.mode = BarcodeNode::Mode::Triggered;
    cfg.windowMs = 200;
    BarcodeNode node(dec, sink, cfg);
    node.begin(0);
    uint32_t seq = 0;

    FakeFrame idle(1, seq++, 10);
    node.onFrame(idle.f, 10);
    check(dec.calls == 0 && sink.events.empty(), "no trigger: frames not decoded");

    node.trigger(100, 105);
    check(node.armed(), "armed");
    FakeFrame early(1, seq++, 95);   // exposed before the box arrived
    node.onFrame(early.f, 110);
    check(dec.calls == 0 && node.stats().preTrigger == 1, "a frame exposed before the trigger is skipped");
    FakeFrame blank(0, seq++, 120);
    node.onFrame(blank.f, 125);
    FakeFrame hit(1, seq++, 150);
    node.onFrame(hit.f, 155);
    check(sink.events.size() == 1 && sink.events[0].type == EventType::Read && sink.events[0].trigger == 1,
          "read with trigger 1");
    check(sink.events.size() == 1 && sink.events[0].frames == 2, "on the second frame of the window");
    check(!node.armed(), "one code closes the window");
    const uint32_t calls = dec.calls;
    FakeFrame after(1, seq++, 170);
    node.onFrame(after.f, 175);
    node.main(400);
    check(dec.calls == calls && sink.events.size() == 1, "nothing more for that trigger (no NoRead)");

    // Nothing read: NoRead at the window's end.
    node.trigger(1000, 1000);
    for (uint32_t t = 1010; t < 1200; t += 33) {
        FakeFrame b(0, seq++, t);
        node.onFrame(b.f, t);
        node.main(t);
    }
    check(sink.events.size() == 1, "no event before the window ends");
    node.main(1199);
    check(sink.events.size() == 1, "not at 199 ms");
    node.main(1200);
    check(sink.events.size() == 2 && sink.events[1].type == EventType::NoRead && sink.events[1].trigger == 2,
          "NoRead for trigger 2 at 200 ms");
    check(sink.events.size() == 2 && sink.events[1].frames == 6 && sink.events[1].tMs == 1000,
          "it says how many frames were tried, and the trigger's time");

    // A trigger while a window is open: the first gets its NoRead.
    node.trigger(2000, 2000);
    node.trigger(2050, 2050);
    check(node.stats().overlaps == 1, "overlap counted");
    check(sink.events.size() == 3 && sink.events[2].type == EventType::NoRead && sink.events[2].trigger == 3,
          "the overlapped trigger ends with a NoRead");
    FakeFrame b2(2, seq++, 2060);
    node.onFrame(b2.f, 2065);
    check(sink.events.size() == 4 && sink.events[3].trigger == 4 && std::strcmp(sink.events[3].read.text, "BOX-0002") == 0,
          "the second box read under trigger 4");

    // Two codes a box.
    RecordingSink sink2;
    cfg.codesPerTrigger = 2;
    BarcodeNode two(dec, sink2, cfg);
    two.begin(0);
    two.trigger(10, 10);
    FakeFrame f1(1, 0, 20);
    two.onFrame(f1.f, 20);
    FakeFrame f1b(1, 1, 40);
    two.onFrame(f1b.f, 40);
    check(sink2.events.size() == 1 && two.armed(), "the same code again isn't the second");
    FakeFrame f3(3, 2, 60);
    two.onFrame(f3.f, 60);
    check(sink2.events.size() == 2 && std::strcmp(sink2.events[1].read.text, "LOT 7") == 0 && !two.armed(),
          "the second different code closes the window");
    two.main(1000);
    check(sink2.events.size() == 2, "no NoRead after reads");

    // Every trigger gets exactly one event (codesPerTrigger 1), whatever
    // the timing: random triggers, frames and codes.
    RecordingSink s3;
    BarcodeNode::Config c3;
    c3.mode = BarcodeNode::Mode::Triggered;
    c3.windowMs = 150;
    BarcodeNode n3(dec, s3, c3);
    std::mt19937 rng(7);
    uint32_t     t = 0xFFFF0000u;   // across the wrap
    n3.begin(t);
    uint32_t triggers = 0, fs = 0;
    for (int i = 0; i < 20000; ++i) {
        t += 1 + rng() % 40;
        const uint32_t r = rng() % 100;
        if (r < 5) {
            n3.trigger(t - rng() % 10, t);
            ++triggers;
        } else if (r < 80) {
            FakeFrame fr(static_cast<uint8_t>(rng() % 6), fs++, t - rng() % 30);
            n3.onFrame(fr.f, t);
        }
        n3.main(t);
    }
    n3.main(t + 1000);
    std::vector<int> per(triggers + 1, 0);
    bool inRange = true;
    for (const BarcodeEvent& e : s3.events) {
        if (e.trigger == 0 || e.trigger > triggers)
            inRange = false;
        else
            ++per[e.trigger];
    }
    bool once = inRange;
    for (uint32_t k = 1; k <= triggers; ++k)
        if (per[k] != 1) once = false;
    std::printf("  %u random triggers, %u reads, %u no-reads, %u overlaps\n", triggers, n3.stats().reads,
                n3.stats().noReads, n3.stats().overlaps);
    check(triggers > 500 && once, "every random trigger got exactly one event");
    bool seqOk = true;
    for (size_t k = 0; k < s3.events.size(); ++k)
        if (s3.events[k].seq != k + 1) seqOk = false;
    check(seqOk, "seq counts every event from 1 without gaps");
}

// ---------------------------------------------------------------------------
static std::vector<std::string> g_json;   // for Python's json module

static void testJson() {
    std::printf("BarcodeJson\n");
    char t[25];
    const struct {
        uint64_t    ms;
        const char* want;
    } dates[] = {{0, "1970-01-01T00:00:00.000Z"},
                 {951782400000ull, "2000-02-29T00:00:00.000Z"},
                 {1797508496789ull, "2026-12-17T11:54:56.789Z"},
                 {4102444799999ull, "2099-12-31T23:59:59.999Z"},
                 {1781708096123ull, "2026-06-17T14:54:56.123Z"}};
    for (const auto& d : dates) {
        formatUtcMs(d.ms, t);
        check(std::strcmp(t, d.want) == 0, d.want);   // expected values from Python's datetime
    }

    NodeIdentity id;
    id.node = "line1-bc";
    id.boot = 3735928559u;
    BarcodeEvent e;
    e.seq = 42;
    e.trigger = 7;
    e.frameSeq = 1234;
    e.frames = 3;
    e.decodeUs = 8120;
    e.utcMs = 1797508496789ull;
    e.read = code(BarcodeFormat::EAN13, "4006381333931");
    char out[kMaxEventJson];
    size_t n = encodeEventJson(e, id, out, sizeof out);
    const char* want =
        "{\"v\":1,\"node\":\"line1-bc\",\"boot\":3735928559,\"seq\":42,\"event\":\"read\",\"trigger\":7,"
        "\"format\":\"EAN-13\",\"text\":\"4006381333931\",\"utc\":\"2026-12-17T11:54:56.789Z\","
        "\"frame\":1234,\"frames\":3,\"decode_us\":8120}";
    check(n == std::strlen(want) && std::strcmp(out, want) == 0, "a read, as the README shows it");
    if (std::strcmp(out, want) != 0) std::printf("  got  %s\n", out);
    g_json.push_back(out);

    check(encodeEventJson(e, id, out, std::strlen(want)) == 0, "one byte short (no room for the NUL): 0");
    check(encodeEventJson(e, id, out, std::strlen(want) + 1) == std::strlen(want), "exactly enough");

    BarcodeEvent nr;
    nr.type = EventType::NoRead;
    nr.seq = 43;
    nr.trigger = 8;
    nr.frames = 15;
    n = encodeEventJson(nr, id, out, sizeof out);
    check(std::strcmp(out, "{\"v\":1,\"node\":\"line1-bc\",\"boot\":3735928559,\"seq\":43,\"event\":\"noread\","
                           "\"trigger\":8,\"frames\":15}") == 0,
          "a no-read without a clock");
    g_json.push_back(out);

    // Escapes and UTF-8.
    BarcodeEvent x;
    x.seq = 1;
    const char nasty[] = "a\"b\\c\x01\x1f\x7f\n\t/Gr\xc3\xb6\xc3\x9f" "e \xe2\x82\xac \xf0\x9f\x93\xa6";
    x.read = code(BarcodeFormat::QRCode, nasty);
    n = encodeEventJson(x, id, out, sizeof out);
    check(std::strstr(out, "\"text\":\"a\\\"b\\\\c\\u0001\\u001f\\u007f\\n\\t/Gr\xc3\xb6\xc3\x9f" "e \xe2\x82\xac \xf0\x9f\x93\xa6\"") != nullptr,
          "quotes, backslash, controls and DEL escaped; UTF-8 kept");
    check(std::strstr(out, "\"hex\"") == nullptr, "valid UTF-8: no hex");
    g_json.push_back(out);

    BarcodeEvent bin;
    bin.seq = 2;
    const char raw[] = {'O', 'K', static_cast<char>(0xFF), static_cast<char>(0xC0), static_cast<char>(0x80), 'Z'};
    bin.read.format = BarcodeFormat::QRCode;
    bin.read.setText(raw, sizeof raw);
    n = encodeEventJson(bin, id, out, sizeof out);
    check(std::strstr(out, "\"text\":\"OK\\ufffd\\ufffd\\ufffdZ\"") != nullptr, "bad bytes become U+FFFD");
    check(std::strstr(out, "\"hex\":\"4f4bffc0805a\"") != nullptr, "and the raw bytes go in hex");
    g_json.push_back(out);

    // Truncated, and the worst case fits kMaxEventJson.
    std::string big(kMaxText + 100, '\x01');
    BarcodeEvent tr;
    tr.seq = 3;
    tr.trigger = 99;
    tr.utcMs = 4102444799999ull;
    tr.read.format = BarcodeFormat::QRCode;
    tr.read.setText(big.data(), big.size());
    check(tr.read.truncated && tr.read.len == kMaxText, "cut at kMaxText");
    n = encodeEventJson(tr, id, out, sizeof out);
    check(n > 0 && std::strstr(out, "\"truncated\":true") != nullptr, "marked truncated");
    std::string worst(kMaxText, '\xff');   // escaped as \ufffd and hex: the largest
    tr.read.setText(worst.data(), worst.size());
    char nodeName[65];
    std::memset(nodeName, 'n', 64);
    nodeName[64] = '\0';
    NodeIdentity longId;
    longId.node = nodeName;
    longId.boot = 0xFFFFFFFFu;
    tr.seq = tr.trigger = tr.frameSeq = tr.decodeUs = 0xFFFFFFFFu;
    tr.frames = 0xFFFF;
    std::memset(tr.label, 0x01, kMaxLabel);   // escaped \u0001 each: the longest label
    tr.label[kMaxLabel] = '\0';
    n = encodeEventJson(tr, longId, out, sizeof out);
    std::printf("  the largest event: %zu bytes of %zu\n", n, kMaxEventJson);
    check(n > 0, "the largest event fits kMaxEventJson");
    g_json.push_back(out);

    // UTF-8 rules.
    check(isUtf8("abc", 3), "ASCII");
    check(isUtf8("\xc2\x80", 2) && isUtf8("\xef\xbf\xbf", 3) && isUtf8("\xf4\x8f\xbf\xbf", 4), "edges that are valid");
    check(!isUtf8("\xc0\x80", 2) && !isUtf8("\xe0\x80\x80", 3) && !isUtf8("\xf0\x80\x80\x80", 4), "overlongs refused");
    check(!isUtf8("\xed\xa0\x80", 3), "a surrogate refused");
    check(!isUtf8("\xf4\x90\x80\x80", 4) && !isUtf8("\xf5\x80\x80\x80", 4), "past U+10FFFF refused");
    check(!isUtf8("\xe2\x82", 2) && !isUtf8("\x80", 1), "cut short or a lone continuation refused");

    // A script's label.
    BarcodeEvent lab;
    lab.seq = 4;
    lab.read.format = BarcodeFormat::EAN13;
    lab.read.setText("4006381333931", 13);
    std::strcpy(lab.label, "carton \"A\"");
    n = encodeEventJson(lab, id, out, sizeof out);
    check(std::strstr(out, "\"label\":\"carton \\\"A\\\"\"") != nullptr, "a label, escaped");
    g_json.push_back(out);
    lab.label[0] = '\0';
    n = encodeEventJson(lab, id, out, sizeof out);
    check(std::strstr(out, "label") == nullptr, "no label: no field");

    NodeStatus sw;
    sw.utcMs = 4102444799999ull;
    sw.uptimeS = sw.frames = sw.dropped = sw.reads = sw.noReads = sw.triggers = sw.overlaps = 0xFFFFFFFFu;
    sw.decodeUsMax = sw.outbox = sw.lost = sw.scriptAccepted = sw.scriptDropped = 0xFFFFFFFFu;
    sw.mode = "continuous";
    sw.camera = "errors";
    sw.script = "failed";
    n = encodeStatusJson(sw, longId, out, sizeof out);
    std::printf("  the largest status: %zu bytes of %zu\n", n, kMaxStatusJson);
    check(n > 0 && std::strstr(out, "\"script\":\"failed\",\"script_accepted\":4294967295,\"script_dropped\":4294967295"),
          "the largest status fits, with the script's fields");
    g_json.push_back(out);

    NodeStatus s;
    s.utcMs = 1797508496789ull;
    s.uptimeS = 3600;
    s.frames = 108000;
    s.dropped = 12;
    s.reads = 900;
    n = encodeStatusJson(s, id, out, sizeof out);
    check(n > 0 && std::strstr(out, "\"state\":\"online\"") && std::strstr(out, "\"dropped\":12"), "status");
    check(std::strstr(out, "script") == nullptr, "no script: no script fields");
    g_json.push_back(out);
    NodeStatus off;
    off.state = "offline";
    n = encodeStatusJson(off, id, out, sizeof out);
    check(std::strcmp(out, "{\"v\":1,\"node\":\"line1-bc\",\"boot\":3735928559,\"state\":\"offline\"}") == 0,
          "the will: offline only");
    g_json.push_back(out);

    // Python's json module reads every one, and gives back the texts.
    if (std::system("python3 -c 'import json' 2>/dev/null") == 0) {
        char path[] = "/tmp/vision_json_XXXXXX";
        const int fd = mkstemp(path);
        std::string all;
        for (const std::string& j : g_json) all += j + "\n";
        check(write(fd, all.data(), all.size()) == static_cast<ssize_t>(all.size()), "wrote the JSON lines");
        close(fd);
        const std::string cmd =
            std::string("python3 -I -c '\n"
                        "import json,sys\n"
                        "lines=open(sys.argv[1],encoding=\"utf-8\").read().splitlines()\n"
                        "d=[json.loads(l) for l in lines]\n"
                        "assert d[0][\"text\"]==\"4006381333931\" and d[0][\"boot\"]==3735928559\n"
                        "assert d[2][\"text\"]==\"a\\\"b\\\\c\\x01\\x1f\\x7f\\n\\t/Gr\\u00f6\\u00dfe \\u20ac \\U0001f4e6\", repr(d[2][\"text\"])\n"
                        "assert bytes.fromhex(d[3][\"hex\"])==b\"OK\\xff\\xc0\\x80Z\"\n"
                        "assert d[4][\"text\"]==\"\\ufffd\"*512 and len(d[4][\"node\"])==64\n"
                        "assert d[4][\"label\"]==\"\\x01\"*32\n"
                        "assert d[5][\"label\"]==\"carton \\\"A\\\"\"\n"
                        "assert d[6][\"script\"]==\"failed\" and d[6][\"script_dropped\"]==4294967295\n"
                        "assert d[7][\"uptime_s\"]==3600 and d[8][\"state\"]==\"offline\"\n"
                        "' ") +
            path;
        check(std::system(cmd.c_str()) == 0, "Python's json reads them all, with the same text");
        unlink(path);
    } else {
        std::printf("  (python3 not found: JSON not cross-checked)\n");
    }
}

// ---------------------------------------------------------------------------
struct PixelFrame {
    std::vector<uint8_t> px;
    GrayImage            g;
    PixelFrame(uint16_t w, uint16_t h, uint32_t stride, uint8_t v) : px(static_cast<size_t>(stride) * h, 0) {
        for (uint16_t y = 0; y < h; ++y) std::memset(&px[static_cast<size_t>(y) * stride], v, w);
        g.data = px.data();
        g.width = w;
        g.height = h;
        g.stride = stride;
    }
};

static void testFrameSlot() {
    std::printf("FrameSlot\n");
    FrameSlot slot(64, 48);
    Frame     f;
    check(!slot.take(f, 10), "nothing yet: take times out");
    for (uint8_t i = 1; i <= 3; ++i) {
        PixelFrame p(40, 30, 50, i);   // a stride wider than the width
        slot.onFrame(p.g, i, 100u * i);
    }
    check(slot.take(f, 0), "a frame waits");
    check(f.seq == 3 && f.tMs == 300 && f.img.width == 40 && f.img.stride == 40 && f.img.data[0] == 3 &&
              f.img.data[40 * 30 - 1] == 3,
          "the newest, rows packed");
    check(slot.stats().dropped == 2, "the two older ones dropped");
    check(!slot.take(f, 5), "taken: none waiting");
    PixelFrame big(65, 10, 65, 1);
    slot.onFrame(big.g, 9, 900);
    check(slot.stats().tooBig == 1 && !slot.take(f, 0), "too wide: refused");

    // Threads: a fast camera, a slow decoder; no frame torn, newest wins.
    FrameSlot          s2(320, 240);
    std::atomic<bool>  done{false};
    std::atomic<int>   torn{0}, backwards{0};
    uint32_t           takenCount = 0;
    std::thread        consumer([&] {
        Frame    fr;
        uint32_t last = 0;
        bool     first = true;
        while (true) {
            if (!s2.take(fr, 50)) {
                if (done) break;
                continue;
            }
            ++takenCount;
            const uint8_t v = static_cast<uint8_t>(fr.seq);
            for (size_t i = 0; i < static_cast<size_t>(fr.img.width) * fr.img.height; i += 97)
                if (fr.img.data[i] != v) {
                    ++torn;
                    break;
                }
            if (!first && fr.seq <= last) ++backwards;
            first = false;
            last = fr.seq;
            std::this_thread::sleep_for(std::chrono::microseconds(300));   // "decoding"
        }
    });
    PixelFrame p(320, 240, 320, 0);
    for (uint32_t i = 0; i < 3000; ++i) {
        std::memset(p.px.data(), static_cast<uint8_t>(i), p.px.size());
        s2.onFrame(p.g, i, i);
        if (i % 7 == 0) std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    done = true;
    consumer.join();
    const FrameSlot::Stats st = s2.stats();
    std::printf("  3000 frames: %u taken, %u dropped\n", st.taken, st.dropped);
    check(torn == 0, "no frame torn");
    check(backwards == 0, "frames only move forward");
    check(st.offered == 3000 && st.taken == takenCount, "counts agree");
    check(st.taken + st.dropped == 3000 || st.taken + st.dropped == 2999, "every frame taken or dropped (one may wait)");
    check(st.dropped > 0, "a slow decoder makes the slot drop");

    // close() wakes a waiting take().
    FrameSlot       s3(8, 8);
    std::atomic<bool> returned{false};
    std::thread     w([&] {
        Frame fr;
        s3.take(fr, 5000);
        returned = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    s3.close();
    w.join();
    check(returned, "close() wakes take()");
}

// ---------------------------------------------------------------------------
struct FakePublisher : iPublisher {
    std::mutex               m;
    std::vector<std::string> topics, bodies;
    std::vector<uint8_t>     qos;
    std::atomic<bool>        refuse{false};
    std::atomic<int>         refuseEvery{0};
    int                      calls = 0;
    bool publish(const char* topic, const void* data, size_t len, uint8_t q) override {
        std::lock_guard<std::mutex> lk(m);
        ++calls;
        if (refuse) return false;
        if (refuseEvery > 0 && calls % refuseEvery == 0) return false;
        topics.push_back(topic);
        bodies.push_back(std::string(static_cast<const char*>(data), len));
        qos.push_back(q);
        return true;
    }
};

static BarcodeEvent readEvent(uint32_t seq) {
    BarcodeEvent e;
    e.seq = seq;
    char t[24];
    std::snprintf(t, sizeof t, "CODE-%u", seq);
    e.read = code(BarcodeFormat::Code128, t);
    return e;
}

static void testSink() {
    std::printf("MqttBarcodeSink\n");
    FakePublisher           pub;
    MqttBarcodeSink::Config c;
    c.readTopic = "dt/bc1/barcode";
    c.statusTopic = "dt/bc1/status";
    c.id.node = "bc1";
    c.id.boot = 5;
    c.outboxEvents = 4;
    MqttBarcodeSink sink(pub, c);

    check(!sink.pump(5), "nothing to send: returns after the timeout");
    pub.refuse = true;
    for (uint32_t i = 1; i <= 6; ++i) sink.onEvent(readEvent(i));
    check(sink.stats().queued == 4 && sink.stats().lost == 2, "outbox of 4: the 5th and 6th lost");
    check(sink.pump(5), "refused: pump says so");
    check(pub.bodies.empty() && sink.stats().outbox == 4, "nothing taken off");
    pub.refuse = false;
    check(!sink.pump(5) && pub.bodies.size() == 4, "all four go when the broker is back");
    bool order = pub.bodies.size() == 4;
    for (size_t i = 0; order && i < 4; ++i) {
        char want[32];
        std::snprintf(want, sizeof want, "\"seq\":%zu,", i + 1);
        order = pub.bodies[i].find(want) != std::string::npos && pub.topics[i] == "dt/bc1/barcode" && pub.qos[i] == 1;
    }
    check(order, "in order, seq 1..4, QoS 1, on the read topic");
    check(sink.stats().outboxPeak == 4 && sink.stats().outbox == 0, "peak and now");

    NodeStatus s1, s2;
    s1.uptimeS = 1;
    s2.uptimeS = 2;
    sink.setStatus(s1);
    sink.setStatus(s2);
    sink.pump(5);
    check(pub.bodies.size() == 5 && pub.topics[4] == "dt/bc1/status" && pub.qos[4] == 0 &&
              pub.bodies[4].find("\"uptime_s\":2") != std::string::npos,
          "status: the newest, QoS 0");
    check(sink.stats().statusSkipped == 1, "the older status skipped");

    // Threads: events from one, the pump in another, refusals at random.
    FakePublisher           p2;
    MqttBarcodeSink::Config c2 = c;
    c2.outboxEvents = 16;
    MqttBarcodeSink   s(p2, c2);
    std::atomic<bool> stop{false};
    std::thread       pumper([&] {
        while (!stop) {
            if (s.pump(10)) std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    });
    p2.refuseEvery = 3;
    for (uint32_t i = 1; i <= 3000; ++i) {
        s.onEvent(readEvent(i));
        if (i % 5 == 0) std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    for (int k = 0; k < 200 && s.stats().outbox > 0; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    stop = true;
    s.close();
    pumper.join();
    const MqttBarcodeSink::Stats st = s.stats();
    std::printf("  3000 events: %u published, %u lost, %u refusals, peak %u\n", st.published, st.lost, st.refused,
                st.outboxPeak);
    bool inc = true;
    long last = 0;
    for (const std::string& b : p2.bodies) {
        const size_t at = b.find("\"seq\":");
        const long   v = std::strtol(b.c_str() + at + 6, nullptr, 10);
        if (v <= last) inc = false;
        last = v;
    }
    check(st.published + st.lost == 3000 && st.published == p2.bodies.size(), "every event published or counted lost");
    check(inc, "published in increasing seq, no repeats");
}

// ---------------------------------------------------------------------------
struct CountingSink : iFrameSink {
    std::mutex            m;
    std::vector<uint8_t>  firstPixels;
    std::vector<uint32_t> seqs;
    void onFrame(const GrayImage& img, uint32_t seq, uint32_t) override {
        std::lock_guard<std::mutex> lk(m);
        firstPixels.push_back(img.data[0]);
        seqs.push_back(seq);
    }
};

static void testFiles() {
    std::printf("PnmImage, PnmFileCamera\n");
    char dir[] = "/tmp/vision_pnm_XXXXXX";
    check(mkdtemp(dir) != nullptr, "temp folder");
    const std::string d = dir;
    for (int i = 0; i < 3; ++i) {
        PnmImage p;
        p.width = 7;
        p.height = 5;
        p.px.assign(35, static_cast<uint8_t>(10 * (i + 1)));
        p.px[34] = 255;
        check(p.save(d + "/f" + std::to_string(i) + ".pgm"), "saved a PGM");
    }
    // A PPM: grey by BT.601.
    {
        std::FILE* f = std::fopen((d + "/g.ppm").c_str(), "wb");
        std::fprintf(f, "P6\n# a comment\n2 1\n255\n");
        const uint8_t rgb[6] = {255, 0, 0, 0, 0, 255};
        std::fwrite(rgb, 1, 6, f);
        std::fclose(f);
    }
    PnmImage back;
    check(back.load(d + "/f1.pgm") && back.width == 7 && back.height == 5 && back.px[0] == 20 && back.px[34] == 255,
          "a PGM read back");
    PnmImage col;
    check(col.load(d + "/g.ppm") && col.px[0] == 76 && col.px[1] == 29, "a PPM in grey (76 for red, 29 for blue)");
    {
        std::FILE* f = std::fopen((d + "/bad.pgm").c_str(), "wb");
        std::fprintf(f, "P5\n4 4\n255\nabc");
        std::fclose(f);
    }
    PnmImage bad;
    std::string err;
    check(!bad.load(d + "/bad.pgm", &err) && err.find("cut short") != std::string::npos, "a short file refused");
    check(!bad.load(d + "/none.pgm"), "a missing file refused");
    std::remove((d + "/bad.pgm").c_str());

    PnmFileCamera::Config cc;
    cc.path = d;
    cc.fps = 200;
    PnmFileCamera cam(cc);
    CountingSink  sink;
    check(cam.start(sink), "the file camera starts");
    for (int i = 0; i < 100 && !cam.finished(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    cam.stop();
    check(cam.finished() && sink.firstPixels.size() == 4, "four files played once");
    check(sink.firstPixels.size() == 4 && sink.firstPixels[0] == 10 && sink.firstPixels[1] == 20 &&
              sink.firstPixels[2] == 30 && sink.firstPixels[3] == 76,
          "in name order");
    check(cam.stats().frames == 4, "camera stats");

    PnmFileCamera::Config none;
    none.path = d + "/missing";
    PnmFileCamera nc(none);
    check(!nc.start(sink) && std::strlen(nc.error()) > 0, "a missing folder refused, with a reason");
    check(std::system((std::string("rm -rf ") + d).c_str()) == 0, "temp folder removed");
}

// --- the decode bench's parts ------------------------------------------------
static void testScale() {
    std::printf("placeScaled\n");
    // A 4x2 source: left half 0, right half 200.
    const uint8_t px[8] = {0, 0, 200, 200, 0, 0, 200, 200};
    GrayImage     src;
    src.data = px;
    src.width = 4;
    src.height = 2;
    src.stride = 4;
    uint8_t   f[64];
    Placement w;
    check(placeScaled(src, 1000, f, 8, 8, 99, &w) && w.x == 2 && w.y == 3 && w.w == 4 && w.h == 2,
          "100%: centred at (2,3), 4x2");
    check(f[0] == 99 && f[3 * 8 + 2] == 0 && f[3 * 8 + 5] == 200 && f[4 * 8 + 4] == 200 && f[5 * 8 + 2] == 99,
          "100%: pixels copied, the rest filled");
    check(placeScaled(src, 500, f, 8, 8, 99, &w) && w.w == 2 && w.h == 1 && f[3 * 8 + 3] == 0 && f[3 * 8 + 4] == 200,
          "50%: 2x1, each pixel the mean of a 2x2 block");
    check(placeScaled(src, 750, f, 8, 8, 99, &w) && w.w == 3 && w.h == 2, "75%: 3x2 (rounded)");
    // 75% across: source pixel 1 (0) and 2 (200) share the middle output pixel half and half.
    check(f[w.y * 8 + w.x] == 0 && f[w.y * 8 + w.x + 1] == 100 && f[w.y * 8 + w.x + 2] == 200,
          "75%: the middle pixel is the area mean (100)");
    check(placeScaled(src, 2000, f, 8, 8, 99, &w) && w.w == 8 && w.h == 4 && f[2 * 8 + 3] == 0 && f[2 * 8 + 4] == 200,
          "200%: an exact enlargement");
    uint8_t keep[64];
    std::memset(keep, 7, sizeof keep);
    std::memcpy(f, keep, sizeof f);
    check(!placeScaled(src, 2500, f, 8, 8, 99, &w) && std::memcmp(f, keep, sizeof f) == 0,
          "too big: refused, the frame untouched");
    check(!placeScaled(src, 0, f, 8, 8, 99) && !placeScaled(src, 100, f, 8, 8, 99), "a scale of 0, or to nothing, refused");
    GrayImage bad;
    check(!placeScaled(bad, 1000, f, 8, 8, 99), "an empty source refused");
    // Brightness is kept at any scale (a uniform source stays uniform).
    std::vector<uint8_t> big(37 * 23, 173);
    GrayImage            b;
    b.data = big.data();
    b.width = 37;
    b.height = 23;
    b.stride = 37;
    std::vector<uint8_t> out(100 * 100);
    bool flat = true;
    for (uint32_t pm : {130u, 333u, 777u, 1000u, 1234u, 2600u}) {
        if (!placeScaled(b, pm, out.data(), 100, 100, 173, &w)) {
            flat = false;
            continue;
        }
        for (uint8_t v : out) flat = flat && v == 173;
    }
    check(flat, "a flat image stays flat at six scales");
    // A stride wider than the image: only the image's bytes are read.
    const uint8_t strided[2 * 3] = {50, 50, 255, 50, 50, 255};
    GrayImage     s2;
    s2.data = strided;
    s2.width = 2;
    s2.height = 2;
    s2.stride = 3;
    check(placeScaled(s2, 500, f, 4, 4, 0, &w) && w.w == 1 && f[w.y * 4 + w.x] == 50, "the stride is honoured");
    check(scaledSize(230, 600) == 138 && scaledSize(5, 500) == 3 && scaledSize(5, 0) == 0, "scaledSize rounds");
}

static uint64_t g_fakeUs = 0;
static uint64_t fakeMicros(void*) { return g_fakeUs; }

// A decoder whose every call takes a set time on the fake clock.
struct TimedDecoder : iBarcodeDecoder {
    std::vector<BarcodeRead> reads;
    std::vector<uint32_t>    costUs;   // per call, cycled
    size_t                   call = 0;
    size_t                   flakyFrom = SIZE_MAX;   // from this call on, report nothing
    size_t decode(const GrayImage&, BarcodeRead* out, size_t max) override {
        g_fakeUs += costUs.empty() ? 1000 : costUs[call % costUs.size()];
        const bool none = call >= flakyFrom;
        ++call;
        if (none) return 0;
        size_t n = 0;
        for (const BarcodeRead& r : reads) {
            if (n == max) break;
            out[n++] = r;
        }
        return n;
    }
};

static void testBench() {
    std::printf("DecodeBench\n");
    uint8_t   px[16] = {};
    GrayImage img;
    img.data = px;
    img.width = 4;
    img.height = 4;
    img.stride = 4;
    BenchExpect ean;
    ean.format = BarcodeFormat::EAN13;
    ean.text = "4006381333931";

    TimedDecoder d;
    d.reads = {code(BarcodeFormat::EAN13, "4006381333931")};
    d.costUs = {3000, 1000, 2000, 5000, 4000};
    DecodeBench b(d, fakeMicros);
    BenchResult r = b.run(img, ean, 5);
    check(r.outcome == BenchOutcome::Read && r.reads == 1 && !r.unstable, "the expected code: read");
    check(r.minUs == 1000 && r.medianUs == 3000 && r.maxUs == 5000, "min, median and max of five runs");
    check(r.got[0] == '\0', "nothing noted for a good read");

    TimedDecoder other;
    other.reads = {code(BarcodeFormat::QRCode, "hello"), code(BarcodeFormat::EAN13, "4006381333931")};
    DecodeBench b2(other, fakeMicros);
    check(b2.run(img, ean, 1).outcome == BenchOutcome::Read, "found among several reads");

    TimedDecoder wrong;
    wrong.reads = {code(BarcodeFormat::EAN13, "4006381333930")};
    DecodeBench b3(wrong, fakeMicros);
    r = b3.run(img, ean, 3);
    check(r.outcome == BenchOutcome::Wrong && std::strcmp(r.got, "EAN-13 4006381333930") == 0,
          "another text: wrong, with what was read");
    TimedDecoder wrongFmt;
    wrongFmt.reads = {code(BarcodeFormat::UPCA, "4006381333931")};
    DecodeBench b4(wrongFmt, fakeMicros);
    check(b4.run(img, ean, 1).outcome == BenchOutcome::Wrong, "the right text in another format: wrong");

    TimedDecoder nothing;
    DecodeBench  b5(nothing, fakeMicros);
    check(b5.run(img, ean, 2).outcome == BenchOutcome::Missed, "nothing read: missed");
    BenchExpect none;
    check(b5.run(img, none, 2).outcome == BenchOutcome::NoneOk, "nothing expected, nothing read: none");
    check(b.run(img, none, 1).outcome == BenchOutcome::FalseRead, "nothing expected, a read: false");

    TimedDecoder flaky;
    flaky.reads = d.reads;
    flaky.flakyFrom = 2;
    DecodeBench b6(flaky, fakeMicros);
    r = b6.run(img, ean, 4);
    check(r.unstable && r.outcome == BenchOutcome::Missed, "runs that disagree: unstable (judged on the last)");

    TimedDecoder slow;
    slow.reads = d.reads;
    DecodeBench b7(slow, fakeMicros);
    check(b7.run(img, ean, 0).minUs == 1000 && slow.call == 1, "0 runs counts as 1");
    slow.call = 0;
    b7.run(img, ean, 500);
    check(slow.call == DecodeBench::kMaxRepeats, "runs held to kMaxRepeats");

    const DecodeBench::Totals& t = b.totals();
    check(t.cases == 2 && t.read == 1 && t.falseReads == 1 && t.medianSumUs == 3000 + 3000 && t.worstUs == 5000,
          "totals: cases, outcomes, median sum, worst");
    b.resetTotals();
    check(b.totals().cases == 0, "totals reset");

    // The report lines.
    char      line[200];
    Placement w;
    w.w = 230;
    w.h = 80;
    BenchResult good;
    good.outcome = BenchOutcome::Read;
    good.minUs = 1200;
    good.medianUs = 1234;
    good.maxUs = 10300;
    DecodeBench::formatLine(line, sizeof line, "ean13.pgm", 100, w, ean, good);
    check(std::string(line) ==
              "ean13.pgm       100% 230x80   read   EAN-13   med 1.234 ms  min 1.200  max 10.300",
          "a report line");
    BenchResult bad = good;
    bad.outcome = BenchOutcome::FalseRead;
    bad.unstable = true;
    std::strcpy(bad.got, "QRCode x");
    DecodeBench::formatLine(line, sizeof line, "noise1", 0, w, none, bad);
    check(std::strstr(line, "FALSE") && std::strstr(line, "unstable  got: QRCode x") && !std::strstr(line, "230x80"),
          "a false read's line: no scale, what was read");
    char tiny[10];
    check(DecodeBench::formatLine(tiny, sizeof tiny, "ean13.pgm", 100, w, ean, good) == 9 && tiny[9] == '\0',
          "a line cut to the buffer");
    DecodeBench::Totals tt;
    tt.cases = 3;
    tt.read = 2;
    tt.missed = 1;
    tt.medianSumUs = 12345;
    tt.worstUs = 999;
    DecodeBench::formatTotals(line, sizeof line, tt);
    check(std::string(line) ==
              "cases 3  read 2  missed 1  wrong 0  none 0  false 0  unstable 0  median sum 12.345 ms  worst 0.999 ms",
          "the totals line");

    // expected.txt lines.
    char        l1[] = "ean13.pgm|EAN-13|4006381333931\r\n";
    const char* file = nullptr;
    BenchExpect e;
    check(DecodeBench::parseExpectLine(l1, &file, &e) && std::strcmp(file, "ean13.pgm") == 0 &&
              e.format == BarcodeFormat::EAN13 && std::strcmp(e.text, "4006381333931") == 0,
          "an expected line, CRLF stripped");
    char l2[] = "scene_none.jpg|-|-";
    check(DecodeBench::parseExpectLine(l2, &file, &e) && e.format == BarcodeFormat::None, "no code expected");
    char l3[] = "x.pgm|Code128|a|b";
    check(DecodeBench::parseExpectLine(l3, &file, &e) && std::strcmp(e.text, "a|b") == 0, "a '|' in the text kept");
    char l4[] = "# comment", l5[] = "", l6[] = "x.pgm|EAN-13", l7[] = "x.pgm|Nope|1";
    check(!DecodeBench::parseExpectLine(l4, &file, &e) && !DecodeBench::parseExpectLine(l5, &file, &e) &&
              !DecodeBench::parseExpectLine(l6, &file, &e) && !DecodeBench::parseExpectLine(l7, &file, &e),
          "comments, blanks, short lines and unknown formats refused");

    // Noise: the same bytes every time, spread over 0..255.
    std::vector<uint8_t> n1(4096), n2(4096);
    DecodeBench::noiseFrame(n1.data(), n1.size(), 7);
    DecodeBench::noiseFrame(n2.data(), n2.size(), 7);
    unsigned lo = 0, hi = 0;
    for (uint8_t v : n1) {
        lo += v < 64;
        hi += v >= 192;
    }
    check(n1 == n2 && lo > 900 && lo < 1150 && hi > 900 && hi < 1150, "noise: repeatable and uniform");
    DecodeBench::noiseFrame(n2.data(), n2.size(), 8);
    check(n1 != n2, "noise: another seed, another frame");
    uint8_t first[4];
    DecodeBench::noiseFrame(first, 4, 1);
    // 1 * 1664525 + 1013904223 = 1015568748 -> top byte 60.
    check(first[0] == 60, "noise: the LCG's first value (the board's must match)");

    // The shared loops: one line a scale (or "too big"), then grey and four noise frames.
    struct Lines {
        std::vector<std::string> v;
        static void add(void* ctx, const char* line) { static_cast<Lines*>(ctx)->v.push_back(line); }
    } lines;
    TimedDecoder loopDec;
    loopDec.reads = {code(BarcodeFormat::EAN13, "4006381333931")};
    DecodeBench          lb(loopDec, fakeMicros);
    std::vector<uint8_t> big(40 * 10, 200);
    GrayImage            bsrc;
    bsrc.data = big.data();
    bsrc.width = 40;
    bsrc.height = 10;
    bsrc.stride = 40;
    std::vector<uint8_t> fr(64 * 64);
    lb.runScaled("x.pgm", bsrc, ean, DecodeBench::kDefaultScales, 6, fr.data(), 64, 1, Lines::add, &lines);
    check(lines.v.size() == 6 && lines.v[0].find("150%") != std::string::npos &&
              lines.v[0].find("60x15") != std::string::npos && lines.v[5].find("50%") != std::string::npos,
          "runScaled: a line for each of the six scales");
    lines.v.clear();
    const unsigned huge[] = {200, 100};
    lb.runScaled("x.pgm", bsrc, ean, huge, 2, fr.data(), 64, 1, Lines::add, &lines);
    check(lines.v.size() == 2 && lines.v[0].find("80x20    too big for the frame") != std::string::npos &&
              lines.v[1].find("read") != std::string::npos,
          "runScaled: too big said, the next scale still run");
    lines.v.clear();
    lb.resetTotals();
    lb.runEmpty(fr.data(), 64, 1, Lines::add, &lines);
    check(lines.v.size() == 5 && lines.v[0].rfind("grey", 0) == 0 && lines.v[4].rfind("noise4", 0) == 0 &&
              lb.totals().falseReads == 5,
          "runEmpty: grey and four noise frames, every read false");
}


static void testPnmParse() {
    std::printf("PnmImage::parse\n");
    const char     txt[] = "P5\n# c\n3 2\n255\n";
    std::vector<uint8_t> b(txt, txt + sizeof txt - 1);
    for (uint8_t v : {1, 2, 3, 4, 5, 6}) b.push_back(v);
    PnmImage p;
    check(p.parse(b.data(), b.size(), "mem") && p.width == 3 && p.height == 2 && p.px[5] == 6, "a PGM from memory");
    std::string err;
    check(!p.parse(b.data(), b.size() - 1, "mem", &err) && err == "mem: file cut short", "cut short, named");
    check(!p.parse(nullptr, 0, "mem", &err) && !p.parse(b.data(), 1), "nothing, or one byte, refused");
    const char hdr[] = "P5 3 2 255";   // no data byte after maxval
    check(!p.parse(reinterpret_cast<const uint8_t*>(hdr), sizeof hdr - 1), "a header alone refused");
}

int main() {
    testFilter();
    testContinuous();
    testTriggered();
    testJson();
    testFrameSlot();
    testSink();
    testFiles();
    testScale();
    testBench();
    testPnmParse();
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
