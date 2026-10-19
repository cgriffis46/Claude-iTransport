// Test helpers for the terminal: a VT100 that rebuilds the screen from
// what xTerminal sends (only the sequences it is allowed to send; any
// other is counted as an error), and a UART that sends one buffer at a
// time, reading it only when that send "finishes", so a buffer changed
// while it is going out shows up as a wrong screen.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
#include "iTransport.h"
#include "iTextSurface.h"
#include "iDisplayDevice.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

class Vt100 {
public:
    Vt100(int w, int h) : w(w), h(h), cells(w * h, '\0'), inv(w * h, false) {}

    void feed(const uint8_t* p, size_t n) { for (size_t i = 0; i < n; ++i) byte(p[i]); }

    // Row r as text; a never-written cell is '.', the degree sign '@'.
    std::string row(int r) const {
        std::string s;
        for (int c = 0; c < w; ++c) {
            const char ch = cells[r * w + c];
            s += ch == 0 ? '.' : ch;
        }
        return s;
    }
    std::string invRow(int r) const {
        std::string s;
        for (int c = 0; c < w; ++c) s += inv[r * w + c] ? '1' : '0';
        return s;
    }
    int w, h;
    int col = 0, row_ = 0;
    bool attr = false, cursorHidden = false;
    int clears = 0, errors = 0, offScreen = 0;

private:
    void put(char c) {
        if (col >= w || row_ >= h) { ++offScreen; return; }
        cells[row_ * w + col] = c;
        inv[row_ * w + col] = attr;
        ++col;
    }
    void byte(uint8_t b) {
        if (utf8) {
            utf8 = false;
            if (b == 0xB0) put('@'); else ++errors;
            return;
        }
        if (state == 0) {
            if (b == 0x1B) { state = 1; return; }
            if (b == 0xC2) { utf8 = true; return; }
            if (b < 0x20 || b > 0x7E || b == '@') { ++errors; return; }
            put((char)b);
            return;
        }
        if (state == 1) {
            if (b == '[') { state = 2; seq.clear(); return; }
            ++errors; state = 0; return;
        }
        if (b >= 0x40 && b <= 0x7E) { state = 0; csi((char)b); return; }
        seq += (char)b;
    }
    void csi(char f) {
        if (f == 'H') {
            int r = 0, c = 0;
            if (std::sscanf(seq.c_str(), "%d;%d", &r, &c) != 2 || r < 1 || c < 1) { ++errors; return; }
            row_ = r - 1; col = c - 1;
        } else if (f == 'm' && seq == "7") attr = true;
        else if (f == 'm' && (seq == "27" || seq == "0")) attr = false;
        else if (f == 'J' && seq == "2") { std::fill(cells.begin(), cells.end(), ' '); std::fill(inv.begin(), inv.end(), false); ++clears; }
        else if (f == 'l' && seq == "?25") cursorHidden = true;
        else ++errors;
    }
    std::vector<char> cells;
    std::vector<bool> inv;
    int state = 0;
    bool utf8 = false;
    std::string seq;
};

// One send in flight at a time. A send finishes at finish(); write()
// is refused until then. The bytes are read from the caller's buffer
// when the send finishes, as DMA would. stuck: refuses everything.
class SlowUart : public iTransport {
public:
    explicit SlowUart(Vt100* vt) : vt(vt) {}
    bool write(const uint8_t* data, size_t len) override {
        ++writes;
        if (stuck || (inFlight && !autoFinish)) { ++refused; return false; }
        if (inFlight) finish();
        inFlight = data; inLen = len;
        return true;
    }
    void finish() {
        if (!inFlight) return;
        if (vt) vt->feed(inFlight, inLen);
        wire.append((const char*)inFlight, inLen);
        bytes += inLen;
        inFlight = nullptr;
    }
    void setRxSink(iTransportRxSink& s) override { sink = &s; }
    void type(const char* s) { for (; *s; ++s) sink->onByteReceived((uint8_t)*s); }
    Vt100* vt;
    const uint8_t* inFlight = nullptr;
    size_t inLen = 0;
    bool stuck = false, autoFinish = false;
    int writes = 0, refused = 0;
    size_t bytes = 0;
    std::string wire;
    iTransportRxSink* sink = nullptr;
};
