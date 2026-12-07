#pragma once
#include <cstddef>
#include <cstdint>

// HTTP dates (RFC 9110 section 5.6.7) and the calendar arithmetic under
// them, for a device without a clock that takes the time from a server's
// Date header.
//
//     uint32_t t;
//     if (httpdate::parse("Sun, 06 Nov 1994 08:49:37 GMT", t)) ...   // 784111777
//
// Proleptic Gregorian, UTC, no leap seconds (a ":60" reads as ":59"), as
// Unix time does. The day arithmetic is Howard Hinnant's days_from_civil and
// civil_from_days (public domain; general knowledge, checked by the test
// against a day-by-day count and the C library's timegm()).
namespace httpdate {

// Days from 1970-01-01 to y-m-d (m 1..12, d 1..31; before 1970 negative).
int32_t daysFromCivil(int32_t y, uint32_t m, uint32_t d);
// The date of a day counted from 1970-01-01.
void civilFromDays(int32_t days, int32_t& y, uint32_t& m, uint32_t& d);
// 28..31; 0 for a month that isn't 1..12.
uint32_t daysInMonth(int32_t y, uint32_t m);
// 0 Sunday .. 6 Saturday.
uint32_t weekday(int32_t days);

// A Date (or Last-Modified, Expires...) header's value to Unix seconds.
// Takes the three forms a recipient must (RFC 9110):
//   IMF-fixdate  "Sun, 06 Nov 1994 08:49:37 GMT"
//   RFC 850      "Sunday, 06-Nov-94 08:49:37 GMT" (years 70..99 are 19xx,
//                00..69 20xx: the RFC's "more than 50 years in the future"
//                rule needs today's date, which the caller hasn't got)
//   asctime      "Sun Nov  6 08:49:37 1994"
// Names in any case, spaces around the value ignored, the weekday not
// checked against the date. false for anything else, an impossible date
// (31 Feb) or time (24:00), and times outside 32-bit Unix time (1970-01-01
// to 2106-02-07 06:28:15).
bool parse(const char* s, uint32_t& utc);

// Unix seconds as an IMF-fixdate: 29 characters and a NUL. false if cap < 30.
bool format(uint32_t utc, char* out, size_t cap);

} // namespace httpdate
