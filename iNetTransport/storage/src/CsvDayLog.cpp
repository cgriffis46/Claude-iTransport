#include "CsvDayLog.h"
#include <cstring>
#include "HttpDate.h"

namespace {

// Fixed-width digits, most significant first.
char* digits(char* o, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; --i) {
        o[i] = static_cast<char>('0' + v % 10);
        v /= 10;
    }
    return o + n;
}

// Decimal digits, no padding; returns the end.
char* decimal(char* o, uint64_t v) {
    char tmp[20];
    int n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + v % 10);
        v /= 10;
    } while (v != 0);
    while (n > 0) *o++ = tmp[--n];
    return o;
}

bool nameOk(const char* s) {
    if (s == nullptr || *s == 0) return false;
    for (; *s; ++s) {
        const char c = *s;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' ||
              c == '-'))
            return false;
    }
    return true;
}

const size_t kMaxNumber = 1 + 15 + 1;   // sign, digits (under 1e15 in all), the point
const size_t kFixed = 20 + 1 + 5 + 1 + 10;   // utc, boot, uptime_s with their commas
const char kFixedHeader[] = "utc,boot,uptime_s";

} // namespace

CsvDayLog::CsvDayLog(iLogStore& store, const Config& cfg, Slot* slots, float* values, size_t capacity,
                     size_t columns, char* text, size_t textCap)
    : store_(store), cfg_(cfg), slots_(slots), values_(values), cap_(capacity), colCap_(columns), text_(text),
      textCap_(textCap) {}

void CsvDayLog::fileName(uint32_t utc, int32_t dayOffsetS, uint16_t boot, char* out) {
    char* o = out;
    if (utc == 0) {
        *o++ = 'b';
        o = digits(o, boot, 5);
    } else {
        const int64_t local = static_cast<int64_t>(utc) + dayOffsetS;
        const int32_t days = static_cast<int32_t>((local >= 0 ? local : local - 86399) / 86400);
        int32_t y;
        uint32_t m, d;
        httpdate::civilFromDays(days, y, m, d);
        o = digits(o, static_cast<uint32_t>(y < 0 ? 0 : y), 4);
        o = digits(o, m, 2);
        o = digits(o, d, 2);
    }
    std::memcpy(o, ".csv", 5);
}

void CsvDayLog::formatUtc(uint32_t utc, char* out) {
    int32_t y;
    uint32_t m, d;
    httpdate::civilFromDays(static_cast<int32_t>(utc / 86400), y, m, d);
    const uint32_t s = utc % 86400;
    char* o = digits(out, static_cast<uint32_t>(y), 4);
    *o++ = '-';
    o = digits(o, m, 2);
    *o++ = '-';
    o = digits(o, d, 2);
    *o++ = 'T';
    o = digits(o, s / 3600, 2);
    *o++ = ':';
    o = digits(o, s / 60 % 60, 2);
    *o++ = ':';
    o = digits(o, s % 60, 2);
    *o++ = 'Z';
    *o = 0;
}

size_t CsvDayLog::formatNumber(float value, uint8_t decimals, char* out) {
    out[0] = 0;
    if (decimals > 6 || value != value) return 0;   // NAN
    double scale = 1;
    for (uint8_t i = 0; i < decimals; ++i) scale *= 10;
    const double x = value < 0 ? -static_cast<double>(value) * scale : static_cast<double>(value) * scale;
    if (!(x < 1e15)) return 0;   // and the infinities
    const uint64_t n = static_cast<uint64_t>(x + 0.5);
    char* o = out;
    if (value < 0 && n != 0) *o++ = '-';
    const uint64_t p = static_cast<uint64_t>(scale);
    o = decimal(o, n / p);
    if (decimals != 0) {
        *o++ = '.';
        o = digits(o, static_cast<uint32_t>(n % p), decimals);
    }
    *o = 0;
    return static_cast<size_t>(o - out);
}

bool CsvDayLog::begin(uint32_t nowMs) {
    ready_ = false;
    if (cfg_.columns == nullptr || cfg_.columnCount == 0 || cfg_.columnCount > colCap_ || cfg_.dir == nullptr ||
        std::strlen(cfg_.dir) + 1 + 12 >= kMaxPath || cfg_.flushRecords == 0)
        return false;
    size_t len = sizeof kFixedHeader - 1;
    size_t maxLine = kFixed + 2;   // and CRLF
    for (uint8_t i = 0; i < cfg_.columnCount; ++i) {
        const Column& c = cfg_.columns[i];
        if (!nameOk(c.name) || c.decimals > 6) return false;
        len += 1 + std::strlen(c.name);
        maxLine += 1 + kMaxNumber;
    }
    if (len + 2 + 1 + maxLine > textCap_) return false;   // the header, its NUL and one record
    char* o = text_;
    std::memcpy(o, kFixedHeader, sizeof kFixedHeader - 1);
    o += sizeof kFixedHeader - 1;
    for (uint8_t i = 0; i < cfg_.columnCount; ++i) {
        *o++ = ',';
        const size_t n = std::strlen(cfg_.columns[i].name);
        std::memcpy(o, cfg_.columns[i].name, n);
        o += n;
    }
    *o++ = '\r';
    *o++ = '\n';
    *o = 0;
    headerLen_ = static_cast<size_t>(o - text_);
    maxLine_ = maxLine;
    lastNow_ = nowMs;
    if (!started_) {
        upMs_ = nowMs;   // nowMs counts from the start
        started_ = true;
    }
    nextCheck_ = nowMs;
    checkNow_ = true;
    ready_ = true;
    return true;
}

uint32_t CsvDayLog::upS(uint32_t nowMs) {
    upMs_ += static_cast<uint32_t>(nowMs - lastNow_);
    lastNow_ = nowMs;
    return static_cast<uint32_t>(upMs_ / 1000);
}

bool CsvDayLog::add(uint32_t nowMs, uint32_t utc, const float* values) {
    if (!ready_) return false;
    const uint32_t up = upS(nowMs);
    if (count_ == cap_) {
        ++stats_.dropped;
        return false;
    }
    const size_t i = (head_ + count_) % cap_;
    slots_[i].utc = utc;
    slots_[i].upS = up;
    slots_[i].addMs = nowMs;
    std::memcpy(values_ + i * colCap_, values, cfg_.columnCount * sizeof(float));
    if (count_++ == 0) fileName(utc, cfg_.dayOffsetS, cfg_.boot, pending_);
    ++stats_.added;
    return true;
}

size_t CsvDayLog::lineLength(size_t k, char* out) const {
    const size_t i = (head_ + k) % cap_;
    const Slot& s = slots_[i];
    char* o = out;
    if (s.utc != 0) {
        formatUtc(s.utc, o);
        o += 20;
    }
    *o++ = ',';
    o = decimal(o, cfg_.boot);
    *o++ = ',';
    o = decimal(o, s.upS);
    for (uint8_t c = 0; c < cfg_.columnCount; ++c) {
        *o++ = ',';
        o += formatNumber(values_[i * colCap_ + c], cfg_.columns[c].decimals, o);
    }
    *o++ = '\r';
    *o++ = '\n';
    return static_cast<size_t>(o - out);
}

void CsvDayLog::path(const char* name, char* out) const {
    const size_t d = std::strlen(cfg_.dir);
    std::memcpy(out, cfg_.dir, d);
    out[d] = '/';
    std::memcpy(out + d + 1, name, std::strlen(name) + 1);
}

// The oldest waiting records that go to the same file, as many as fit the
// text buffer, in one append.
bool CsvDayLog::writeSome(uint32_t nowMs) {
    char* const lines = text_ + headerLen_ + 1;
    const size_t room = textCap_ - headerLen_ - 1;
    size_t len = 0, n = 0;
    char name[13];
    while (n < count_) {
        const Slot& s = slots_[(head_ + n) % cap_];
        fileName(s.utc, cfg_.dayOffsetS, cfg_.boot, name);
        if (std::strcmp(name, pending_) != 0) break;
        if (len + maxLine_ > room) break;
        len += lineLength(n, lines + len);
        ++n;
    }
    char p[kMaxPath];
    path(pending_, p);
    const iLogStore::Result r = store_.appendLog(p, text_, reinterpret_cast<const uint8_t*>(lines), len);
    if (r != iLogStore::Result::Ok) {
        if (r == iLogStore::Result::Busy) {
            ++stats_.busy;
        } else {
            ++stats_.failures;
            if (r == iLogStore::Result::NoSpace) {
                ++stats_.full;
                checkNow_ = true;
            }
        }
        holdOff_ = true;
        holdStart_ = nowMs;
        return false;
    }
    ++stats_.appends;
    stats_.written += static_cast<uint32_t>(n);
    std::memcpy(lastFile_, p, std::strlen(p) + 1);
    head_ = (head_ + n) % cap_;
    count_ -= n;
    if (count_ != 0) fileName(slots_[head_].utc, cfg_.dayOffsetS, cfg_.boot, pending_);
    else pending_[0] = 0;
    return true;
}

namespace {

// The order old files go in: other starts' undated files (the start
// furthest back first), then days, oldest first. 0: not one of the log's
// files, or this start's undated one: kept.
uint32_t ageKey(const char* name, size_t len, uint16_t boot) {
    if (len != 12 || std::strcmp(name + 8, ".csv") != 0) {
        if (len != 10 || name[0] != 'b' || std::strcmp(name + 6, ".csv") != 0) return 0;
        uint32_t n = 0;
        for (int i = 1; i <= 5; ++i) {
            if (name[i] < '0' || name[i] > '9') return 0;
            n = n * 10 + static_cast<uint32_t>(name[i] - '0');
        }
        if (n > 0xFFFF) return 0;
        const uint32_t back = (static_cast<uint32_t>(boot) - n) & 0xFFFF;   // starts ago
        return back == 0 ? 0 : 0x10000 - back;
    }
    uint32_t n = 0;
    for (int i = 0; i < 8; ++i) {
        if (name[i] < '0' || name[i] > '9') return 0;
        n = n * 10 + static_cast<uint32_t>(name[i] - '0');
    }
    return 100000000 + n;
}

struct Oldest {
    uint16_t    boot;
    const char* keep1;   // names never chosen
    const char* keep2;
    uint32_t    key = 0;
    size_t      size = 0;
    char        name[13] = {};
};

void pickOldest(const char* name, size_t size, void* ctx) {
    Oldest& o = *static_cast<Oldest*>(ctx);
    const size_t len = std::strlen(name);
    if (len > 12 || std::strcmp(name, o.keep1) == 0 || std::strcmp(name, o.keep2) == 0) return;
    const uint32_t k = ageKey(name, len, o.boot);
    if (k == 0 || (o.key != 0 && k >= o.key)) return;
    o.key = k;
    o.size = size;
    std::memcpy(o.name, name, len + 1);
}

} // namespace

void CsvDayLog::checkSpace(uint32_t nowMs) {
    nextCheck_ = nowMs + cfg_.spaceCheckMs;
    checkNow_ = false;
    ++stats_.spaceChecks;
    uint64_t total = 0, free = 0;
    if (!store_.space(total, free)) return;
    stats_.freeBytes = free;
    const size_t d = std::strlen(cfg_.dir);
    const char* last = lastFile_[0] ? lastFile_ + d + 1 : "";
    uint8_t removed = 0;
    for (; removed < cfg_.maxDeletes && free < cfg_.minFreeBytes; ++removed) {
        Oldest o;
        o.boot = cfg_.boot;
        o.keep1 = pending_;
        o.keep2 = last;
        if (!store_.listDir(cfg_.dir, pickOldest, &o) || o.key == 0) break;   // nothing left to remove
        char p[kMaxPath];
        path(o.name, p);
        if (store_.removeLog(p) != iLogStore::Result::Ok) {
            ++stats_.deleteFailures;
            break;   // being read, or broken: the next check
        }
        ++stats_.deleted;
        free += o.size;   // about: LittleFS frees whole blocks, and its metadata
    }
    // Removed some: measure again soon rather than trust the sum (and go on
    // if it wasn't enough).
    if (removed != 0) nextCheck_ = nowMs + cfg_.retryMs;
}

void CsvDayLog::poll(uint32_t nowMs) {
    if (!ready_) return;
    upS(nowMs);
    if (holdOff_ && static_cast<uint32_t>(nowMs - holdStart_) >= cfg_.retryMs) holdOff_ = false;
    if (!holdOff_ && count_ != 0) {
        const bool due = flushAsked_ || count_ >= cfg_.flushRecords || count_ == cap_ ||
                         static_cast<uint32_t>(nowMs - slots_[head_].addMs) >= cfg_.flushMs;
        if (due) {
            // Each file the waiting records go to, until one refuses.
            while (count_ != 0 && writeSome(nowMs)) {
            }
            if (count_ == 0) flushAsked_ = false;
        }
    }
    if (checkNow_ || static_cast<int32_t>(nowMs - nextCheck_) >= 0) checkSpace(nowMs);
}
