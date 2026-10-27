#include "RainMessages.h"

namespace rain {

namespace {

void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

} // namespace

void encodeReport(const Report& r, uint8_t out[kReportBytes]) {
	out[0] = kMessageVersion;
	out[1] = r.flags;
	put16(out + 2, r.seq);
	put32(out + 4, r.total);
	put32(out + 8, r.unixTime);
	put16(out + 12, r.rate);
	put16(out + 14, r.peakRate);
	put16(out + 16, r.batteryMv);
	put16(out + 18, r.bounces);
}

bool decodeReport(const uint8_t* in, uint8_t len, Report* r) {
	if (len < kReportBytes || in[0] != kMessageVersion) return false;
	r->flags = in[1];
	r->seq = get16(in + 2);
	r->total = get32(in + 4);
	r->unixTime = get32(in + 8);
	r->rate = get16(in + 12);
	r->peakRate = get16(in + 14);
	r->batteryMv = get16(in + 16);
	r->bounces = get16(in + 18);
	return true;
}

void encodeTimeSync(uint64_t utcMs, uint8_t out[kTimeSyncBytes]) {
	out[0] = kMessageVersion;
	out[1] = 0;
	put32(out + 2, (uint32_t)utcMs);
	put32(out + 6, (uint32_t)(utcMs >> 32));
}

bool decodeTimeSync(const uint8_t* in, uint8_t len, uint64_t* utcMs) {
	if (len < kTimeSyncBytes || in[0] != kMessageVersion) return false;
	*utcMs = (uint64_t)get32(in + 2) | ((uint64_t)get32(in + 6) << 32);
	return true;
}

} // namespace rain
