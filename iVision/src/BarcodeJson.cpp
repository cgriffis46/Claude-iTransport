#include "BarcodeJson.h"
#include <cstring>

namespace vision {

namespace {

// Writes into a fixed buffer; once anything doesn't fit, ok() stays false.
class Out {
public:
    Out(char* buf, size_t cap) : buf_(buf), cap_(cap) {}

    void raw(const char* s) { raw(s, std::strlen(s)); }
    void raw(const char* s, size_t n) {
        if (!ok_ || n + 1 > cap_ - len_) {   // keep room for the NUL
            ok_ = false;
            return;
        }
        std::memcpy(buf_ + len_, s, n);
        len_ += n;
    }
    void ch(char c) { raw(&c, 1); }

    void u64(uint64_t v) {
        char tmp[21];
        size_t i = sizeof tmp;
        do {
            tmp[--i] = static_cast<char>('0' + v % 10);
            v /= 10;
        } while (v != 0);
        raw(tmp + i, sizeof tmp - i);
    }

    // A JSON string: quotes, escapes, and anything not UTF-8 as U+FFFD.
    void str(const char* s, size_t n) {
        ch('"');
        size_t i = 0;
        while (i < n && ok_) {
            const uint8_t c = static_cast<uint8_t>(s[i]);
            if (c < 0x80) {
                switch (c) {
                    case '"': raw("\\\""); break;
                    case '\\': raw("\\\\"); break;
                    case '\b': raw("\\b"); break;
                    case '\f': raw("\\f"); break;
                    case '\n': raw("\\n"); break;
                    case '\r': raw("\\r"); break;
                    case '\t': raw("\\t"); break;
                    default:
                        if (c < 0x20 || c == 0x7F) {
                            static const char kHex[] = "0123456789abcdef";
                            char u[6] = {'\\', 'u', '0', '0', kHex[c >> 4], kHex[c & 15]};
                            raw(u, 6);
                        } else {
                            ch(static_cast<char>(c));
                        }
                }
                ++i;
                continue;
            }
            const size_t seq = utf8Len(s + i, n - i);
            if (seq == 0) {
                raw("\\ufffd");
                ++i;
            } else {
                raw(s + i, seq);
                i += seq;
            }
        }
        ch('"');
    }

    void key(const char* k) {
        if (fields_++ > 0) ch(',');
        ch('"');
        raw(k);
        raw("\":");
    }
    void kv(const char* k, uint64_t v) {
        key(k);
        u64(v);
    }
    void kvs(const char* k, const char* v) {
        key(k);
        str(v, std::strlen(v));
    }

    size_t finish() {
        if (!ok_) return 0;
        buf_[len_] = '\0';
        return len_;
    }

    // The length of the well-formed UTF-8 sequence starting at s, or 0.
    static size_t utf8Len(const char* s, size_t avail) {
        const uint8_t c = static_cast<uint8_t>(s[0]);
        size_t   n;
        uint32_t cp;
        if (c >= 0xC2 && c <= 0xDF) {
            n = 2;
            cp = c & 0x1F;
        } else if (c >= 0xE0 && c <= 0xEF) {
            n = 3;
            cp = c & 0x0F;
        } else if (c >= 0xF0 && c <= 0xF4) {
            n = 4;
            cp = c & 0x07;
        } else {
            return 0;   // ASCII is handled by the caller; 0x80..0xC1 and 0xF5.. never start one
        }
        if (avail < n) return 0;
        for (size_t k = 1; k < n; ++k) {
            const uint8_t cc = static_cast<uint8_t>(s[k]);
            if ((cc & 0xC0) != 0x80) return 0;
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (n == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return 0;   // overlong, surrogate
        if (n == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return 0;
        return n;
    }

private:
    char*  buf_;
    size_t cap_;
    size_t len_ = 0;
    int    fields_ = 0;
    bool   ok_ = true;
};

void header(Out& o, const NodeIdentity& id) {
    o.ch('{');
    o.kv("v", 1);
    o.kvs("node", id.node ? id.node : "");
    o.kv("boot", id.boot);
}

// Hinnant's civil_from_days (public domain): days since 1970-01-01 to a date.
void civilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t  era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = static_cast<int64_t>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y += m <= 2;
}

void put(char* p, unsigned v, int digits) {
    for (int i = digits - 1; i >= 0; --i) {
        p[i] = static_cast<char>('0' + v % 10);
        v /= 10;
    }
}

}  // namespace

bool isUtf8(const char* s, size_t n) {
    size_t i = 0;
    while (i < n) {
        if (static_cast<uint8_t>(s[i]) < 0x80) {
            ++i;
            continue;
        }
        const size_t k = Out::utf8Len(s + i, n - i);
        if (k == 0) return false;
        i += k;
    }
    return true;
}

void formatUtcMs(uint64_t utcMs, char out[25]) {
    const int64_t  days = static_cast<int64_t>(utcMs / 86400000u);
    const uint32_t msOfDay = static_cast<uint32_t>(utcMs % 86400000u);
    int64_t  y;
    unsigned m, d;
    civilFromDays(days, y, m, d);
    put(out, static_cast<unsigned>(y % 10000), 4);
    out[4] = '-';
    put(out + 5, m, 2);
    out[7] = '-';
    put(out + 8, d, 2);
    out[10] = 'T';
    put(out + 11, msOfDay / 3600000u, 2);
    out[13] = ':';
    put(out + 14, msOfDay / 60000u % 60, 2);
    out[16] = ':';
    put(out + 17, msOfDay / 1000u % 60, 2);
    out[19] = '.';
    put(out + 20, msOfDay % 1000u, 3);
    out[23] = 'Z';
    out[24] = '\0';
}

size_t encodeEventJson(const BarcodeEvent& e, const NodeIdentity& id, char* out, size_t cap) {
    if (out == nullptr || cap == 0) return 0;
    Out o(out, cap);
    header(o, id);
    o.kv("seq", e.seq);
    o.kvs("event", e.type == EventType::Read ? "read" : "noread");
    if (e.trigger != 0) o.kv("trigger", e.trigger);
    if (e.type == EventType::Read) {
        o.kvs("format", formatName(e.read.format));
        o.key("text");
        o.str(e.read.text, e.read.len);
        if (!isUtf8(e.read.text, e.read.len)) {
            static const char kHex[] = "0123456789abcdef";
            o.key("hex");
            o.ch('"');
            for (size_t i = 0; i < e.read.len; ++i) {
                const uint8_t c = static_cast<uint8_t>(e.read.text[i]);
                const char    h[2] = {kHex[c >> 4], kHex[c & 15]};
                o.raw(h, 2);
            }
            o.ch('"');
        }
        if (e.read.truncated) {
            o.key("truncated");
            o.raw("true");
        }
        if (e.label[0] != '\0') {
            o.key("label");
            o.str(e.label, std::strlen(e.label));
        }
    }
    if (e.utcMs != 0) {
        char t[25];
        formatUtcMs(e.utcMs, t);
        o.kvs("utc", t);
    }
    if (e.type == EventType::Read) o.kv("frame", e.frameSeq);
    if (e.trigger != 0) o.kv("frames", e.frames);
    if (e.type == EventType::Read) o.kv("decode_us", e.decodeUs);
    o.ch('}');
    return o.finish();
}

size_t encodeStatusJson(const NodeStatus& s, const NodeIdentity& id, char* out, size_t cap) {
    if (out == nullptr || cap == 0) return 0;
    Out o(out, cap);
    header(o, id);
    o.kvs("state", s.state ? s.state : "online");
    if (s.state == nullptr || std::strcmp(s.state, "offline") != 0) {
        if (s.utcMs != 0) {
            char t[25];
            formatUtcMs(s.utcMs, t);
            o.kvs("utc", t);
        }
        o.kv("uptime_s", s.uptimeS);
        o.kvs("mode", s.mode ? s.mode : "");
        o.kvs("camera", s.camera ? s.camera : "");
        o.kv("frames", s.frames);
        o.kv("dropped", s.dropped);
        o.kv("reads", s.reads);
        o.kv("noreads", s.noReads);
        o.kv("triggers", s.triggers);
        o.kv("overlaps", s.overlaps);
        o.kv("decode_us_max", s.decodeUsMax);
        o.kv("outbox", s.outbox);
        o.kv("lost", s.lost);
        if (s.script != nullptr) {
            o.kvs("script", s.script);
            o.kv("script_accepted", s.scriptAccepted);
            o.kv("script_dropped", s.scriptDropped);
        }
    }
    o.ch('}');
    return o.finish();
}

}  // namespace vision
