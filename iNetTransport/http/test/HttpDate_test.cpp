// Host test for httpdate: RFC 9110's own three examples, every day from 1970
// to 2106 against a day-by-day count and the C library's timegm()/gmtime_r(),
// round trips through format(), random times, and what must be refused.
//
//   g++ -std=c++14 -Wall -Wextra -Iinc test/HttpDate_test.cpp src/HttpDate.cpp -o HttpDate_test
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include "HttpDate.h"

static int g_failures = 0;
static void check(bool ok, const char* what) {
    std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

static bool parsesTo(const char* s, uint32_t want) {
    uint32_t t = 0;
    const bool ok = httpdate::parse(s, t);
    if (!ok || t != want) std::printf("    \"%s\": %s %lu, want %lu\n", s, ok ? "got" : "refused", (unsigned long)t, (unsigned long)want);
    return ok && t == want;
}
static bool refused(const char* s) {
    uint32_t t = 12345;
    const bool ok = httpdate::parse(s, t);
    if (ok) std::printf("    \"%s\" taken as %lu\n", s, (unsigned long)t);
    return !ok && t == 12345;
}

int main() {
    std::printf("RFC 9110's examples (all one instant, 784111777):\n");
    check(parsesTo("Sun, 06 Nov 1994 08:49:37 GMT", 784111777), "IMF-fixdate");
    check(parsesTo("Sunday, 06-Nov-94 08:49:37 GMT", 784111777), "RFC 850");
    check(parsesTo("Sun Nov  6 08:49:37 1994", 784111777), "asctime");
    check(parsesTo("  Sun, 06 Nov 1994 08:49:37 GMT \t", 784111777), "spaces around the value");
    check(parsesTo("sun, 06 NOV 1994 08:49:37 gmt", 784111777), "names in any case");
    check(parsesTo("Mon, 06 Nov 1994 08:49:37 GMT", 784111777), "the weekday isn't checked");
    check(parsesTo("Thu, 01 Jan 1970 00:00:00 GMT", 0), "the epoch");
    check(parsesTo("Sun, 07 Feb 2106 06:28:15 GMT", 0xFFFFFFFFu), "the last 32-bit second");
    check(parsesTo("Wed, 31 Dec 2025 23:59:60 GMT", 1767225599), "a leap second reads as :59");
    check(parsesTo("Thursday, 01-Jan-70 00:00:00 GMT", 0), "RFC 850 year 70 is 1970");
    check(parsesTo("Tuesday, 01-Jan-69 00:00:00 GMT", 3124224000u), "RFC 850 year 69 is 2069");
    check(parsesTo("Mon Dec 07 12:00:00 2026", 1796644800u), "asctime with a two-digit day");

    std::printf("Refused:\n");
    const char* bad[] = {
        "", "   ", "Sun, 06 Nov 1994 08:49:37", "Sun, 06 Nov 1994 08:49:37 UTC", "Sun, 06 Nov 1994 08:49:37 GMT x",
        "Sun, 6 Nov 1994 08:49:37 GMT", "Sun, 06 Nov 94 08:49:37 GMT", "Sun, 06 Nov 1994 8:49:37 GMT",
        "Sun, 06 Nob 1994 08:49:37 GMT", "Sux, 06 Nov 1994 08:49:37 GMT", "Sun 06 Nov 1994 08:49:37 GMT",
        "Sun, 31 Feb 1994 08:49:37 GMT", "Sun, 29 Feb 2100 08:49:37 GMT", "Sun, 00 Nov 1994 08:49:37 GMT",
        "Sun, 06 Nov 1994 24:00:00 GMT", "Sun, 06 Nov 1994 23:60:00 GMT", "Sun, 06 Nov 1994 23:59:61 GMT",
        "Wed, 31 Dec 1969 23:59:59 GMT", "Sun, 07 Feb 2106 06:28:16 GMT", "Fri, 01 Jan 2106 00:00:00 GMT x",
        "Sunday, 06-Nov-1994 08:49:37 GMT", "Sun, 06-Nov-94 08:49:37 GMT", "Sunday, 06 Nov 1994 08:49:37 GMT",
        "Sun Nov 6 08:49:37 1994", "Sun Nov  6 08:49:37 94", "Sun Nov 06 08:49:37 1994 GMT", "Sun Nov   6 08:49:37 1994",
        "2026-12-07T12:00:00Z", "1796644800",
    };
    bool allBad = true;
    for (const char* b : bad) allBad = refused(b) && allBad;
    check(allBad, "29 malformed or impossible dates, untouched output");
    uint32_t none = 0;
    check(!httpdate::parse(nullptr, none), "nullptr");

    std::printf("Every day 1970..2106-02-07:\n");
    {
        int32_t y = 1970;
        uint32_t m = 1, d = 1, wd = 4;   // a Thursday
        bool countOk = true, libOk = true, roundOk = true, parseOk = true;
        for (int32_t day = 0; day <= 49710; ++day) {   // 2106-02-07 is day 49710
            if (httpdate::daysFromCivil(y, m, d) != day) countOk = false;
            int32_t yy;
            uint32_t mm, dd;
            httpdate::civilFromDays(day, yy, mm, dd);
            if (yy != y || mm != m || dd != d || httpdate::weekday(day) != wd) countOk = false;
            const int32_t k = day == 49710 ? 1 : day % 23;   // a time of day too (the last day ends at 06:28:15)
            const uint32_t t = static_cast<uint32_t>(day) * 86400u + 3723u * static_cast<uint32_t>(k);
            struct tm tm = {};
            tm.tm_year = y - 1900, tm.tm_mon = static_cast<int>(m) - 1, tm.tm_mday = static_cast<int>(d);
            tm.tm_hour = k, tm.tm_min = 2 * k, tm.tm_sec = 3 * k;
            if (static_cast<int64_t>(timegm(&tm)) != static_cast<int64_t>(t) || tm.tm_wday != static_cast<int>(wd))
                libOk = false;
            char buf[30];
            uint32_t back = 0;
            if (!httpdate::format(t, buf, sizeof buf) || !httpdate::parse(buf, back) || back != t) roundOk = false;
            char lib[40];
            const time_t tt = static_cast<time_t>(t);
            struct tm g;
            gmtime_r(&tt, &g);
            strftime(lib, sizeof lib, "%a, %d %b %Y %H:%M:%S GMT", &g);
            if (std::strcmp(lib, buf) != 0) parseOk = false;
            if (++wd == 7) wd = 0;
            if (++d > httpdate::daysInMonth(y, m)) {
                d = 1;
                if (++m > 12) m = 1, ++y;
            }
        }
        check(countOk, "daysFromCivil/civilFromDays/weekday agree with counting days");
        check(libOk, "and with timegm() (date, time, weekday)");
        check(roundOk, "format() then parse() gives the same second");
        check(parseOk, "format() writes what strftime(\"%a, %d %b %Y %H:%M:%S GMT\") does");
    }

    std::printf("Random times in all three forms:\n");
    {
        std::mt19937 rng(20261207);
        bool ok = true;
        for (int i = 0; i < 200000; ++i) {
            const uint32_t t = rng();
            const time_t tt = static_cast<time_t>(t);
            struct tm g;
            gmtime_r(&tt, &g);
            char a[64], b[64], c[64];
            strftime(a, sizeof a, "%a, %d %b %Y %H:%M:%S GMT", &g);
            strftime(b, sizeof b, "%A, %d-%b-%y %H:%M:%S GMT", &g);
            strftime(c, sizeof c, "%a %b %e %H:%M:%S %Y", &g);
            uint32_t ta = 0, tb = 0, tc = 0;
            const bool rfc850 = g.tm_year >= 70 && g.tm_year < 170;   // 1970..2069: two digits are enough
            if (!httpdate::parse(a, ta) || ta != t || !httpdate::parse(c, tc) || tc != t ||
                (rfc850 && (!httpdate::parse(b, tb) || tb != t))) {
                std::printf("    %lu: \"%s\" \"%s\" \"%s\"\n", (unsigned long)t, a, b, c);
                ok = false;
                break;
            }
        }
        check(ok, "200000 random seconds from strftime(), as IMF-fixdate, RFC 850 (to 2069) and asctime");
    }
    char small[29];
    check(!httpdate::format(0, small, sizeof small), "format() refuses a 29 byte buffer");

    std::printf("%s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}
