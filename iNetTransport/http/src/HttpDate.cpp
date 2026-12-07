#include "HttpDate.h"

namespace httpdate {

namespace {

const char kMonths[12][4] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
const char kDays[7][4] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
const char* const kLongDays[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};

char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool digit(char c) {
    return c >= '0' && c <= '9';
}

// Matches word (any case) at p; moves p past it.
bool word(const char*& p, const char* w) {
    const char* q = p;
    for (; *w; ++w, ++q)
        if (lower(*q) != lower(*w)) return false;
    p = q;
    return true;
}

bool lit(const char*& p, char c) {
    if (*p != c) return false;
    ++p;
    return true;
}

// Exactly n digits.
bool num(const char*& p, int n, uint32_t& v) {
    v = 0;
    for (int i = 0; i < n; ++i) {
        if (!digit(p[i])) return false;
        v = v * 10 + static_cast<uint32_t>(p[i] - '0');
    }
    p += n;
    return true;
}

bool month(const char*& p, uint32_t& m) {
    for (uint32_t i = 0; i < 12; ++i)
        if (word(p, kMonths[i])) {
            m = i + 1;
            return true;
        }
    return false;
}

bool shortDay(const char*& p) {
    for (const auto& d : kDays)
        if (word(p, d)) return true;
    return false;
}

bool longDay(const char*& p) {
    for (const char* d : kLongDays)
        if (word(p, d)) return true;
    return false;
}

// "hh:mm:ss"
bool timeOfDay(const char*& p, uint32_t& h, uint32_t& mi, uint32_t& s) {
    return num(p, 2, h) && lit(p, ':') && num(p, 2, mi) && lit(p, ':') && num(p, 2, s);
}

bool make(int32_t y, uint32_t mo, uint32_t d, uint32_t h, uint32_t mi, uint32_t s, uint32_t& utc) {
    if (y < 1970 || y > 2106) return false;   // and no later than 2106-02-07 06:28:15, below
    if (d < 1 || d > daysInMonth(y, mo)) return false;
    if (h > 23 || mi > 59 || s > 60) return false;
    if (s == 60) s = 59;   // a leap second: Unix time has none
    const int64_t t = static_cast<int64_t>(daysFromCivil(y, mo, d)) * 86400 + h * 3600 + mi * 60 + s;
    if (t < 0 || t > 0xFFFFFFFFLL) return false;
    utc = static_cast<uint32_t>(t);
    return true;
}

void two(char* o, uint32_t v) {
    o[0] = static_cast<char>('0' + v / 10 % 10);
    o[1] = static_cast<char>('0' + v % 10);
}

} // namespace

int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d) {
    y -= m <= 2;
    const int32_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);                    // [0, 399]
    const uint32_t doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;          // [0, 365]
    const uint32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;                     // [0, 146096]
    return era * 146097 + static_cast<int32_t>(doe) - 719468;
}

void civilFromDays(int32_t z, int32_t& y, uint32_t& m, uint32_t& d) {
    z += 719468;
    const int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = static_cast<uint32_t>(z - era * 146097);                  // [0, 146096]
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;     // [0, 399]
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);                   // [0, 365]
    const uint32_t mp = (5 * doy + 2) / 153;                                        // [0, 11]
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int32_t>(yoe) + era * 400 + (m <= 2);
}

uint32_t daysInMonth(int32_t y, uint32_t m) {
    static const uint8_t kLen[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return kLen[m - 1];
}

uint32_t weekday(int32_t days) {
    return static_cast<uint32_t>(days >= -4 ? (days + 4) % 7 : (days + 5) % 7 + 6);
}

bool parse(const char* s, uint32_t& utc) {
    if (s == nullptr) return false;
    const char* p = s;
    while (*p == ' ' || *p == '\t') ++p;
    uint32_t d = 0, mo = 0, y = 0, h = 0, mi = 0, sec = 0;
    int32_t year = 0;
    const char* start = p;
    if (shortDay(p) && lit(p, ',')) {
        // IMF-fixdate
        if (!(lit(p, ' ') && num(p, 2, d) && lit(p, ' ') && month(p, mo) && lit(p, ' ') && num(p, 4, y) &&
              lit(p, ' ') && timeOfDay(p, h, mi, sec) && lit(p, ' ') && word(p, "GMT")))
            return false;
        year = static_cast<int32_t>(y);
    } else if ((p = start, longDay(p)) && lit(p, ',')) {
        // RFC 850
        if (!(lit(p, ' ') && num(p, 2, d) && lit(p, '-') && month(p, mo) && lit(p, '-') && num(p, 2, y) &&
              lit(p, ' ') && timeOfDay(p, h, mi, sec) && lit(p, ' ') && word(p, "GMT")))
            return false;
        year = static_cast<int32_t>(y < 70 ? 2000 + y : 1900 + y);
    } else if ((p = start, shortDay(p)) && lit(p, ' ')) {
        // asctime: the day is two digits or a space and one
        if (!(month(p, mo) && lit(p, ' '))) return false;
        if (*p == ' ') {
            ++p;
            if (!num(p, 1, d)) return false;
        } else if (!num(p, 2, d)) {
            return false;
        }
        if (!(lit(p, ' ') && timeOfDay(p, h, mi, sec) && lit(p, ' ') && num(p, 4, y))) return false;
        year = static_cast<int32_t>(y);
    } else {
        return false;
    }
    while (*p == ' ' || *p == '\t') ++p;
    if (*p != '\0') return false;
    return make(year, mo, d, h, mi, sec, utc);
}

bool format(uint32_t utc, char* out, size_t cap) {
    if (out == nullptr || cap < 30) return false;
    const int32_t days = static_cast<int32_t>(utc / 86400);
    const uint32_t sec = utc % 86400;
    int32_t y;
    uint32_t m, d;
    civilFromDays(days, y, m, d);
    const char* wd = kDays[weekday(days)];
    char* o = out;
    *o++ = wd[0], *o++ = wd[1], *o++ = wd[2], *o++ = ',', *o++ = ' ';
    two(o, d), o += 2, *o++ = ' ';
    const char* mn = kMonths[m - 1];
    *o++ = mn[0], *o++ = mn[1], *o++ = mn[2], *o++ = ' ';
    two(o, static_cast<uint32_t>(y) / 100), two(o + 2, static_cast<uint32_t>(y) % 100), o += 4, *o++ = ' ';
    two(o, sec / 3600), o += 2, *o++ = ':';
    two(o, sec / 60 % 60), o += 2, *o++ = ':';
    two(o, sec % 60), o += 2;
    *o++ = ' ', *o++ = 'G', *o++ = 'M', *o++ = 'T', *o = '\0';
    return true;
}

} // namespace httpdate
