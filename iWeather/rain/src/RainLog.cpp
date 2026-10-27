#include "RainLog.h"
#include <stdio.h>
#include <string.h>
#include "RtcDate.h"

namespace rain {

namespace {

void put16(uint8_t* p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (uint8_t)(v >> (8 * i)); }
uint16_t get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint32_t monthStart(uint16_t year, uint8_t month) {
	return (uint32_t)rtc::daysFromCivil(year, month, 1) * 86400u;
}

} // namespace

bool monthOf(uint64_t utcMs, uint16_t* year, uint8_t* month, uint32_t* startUnix) {
	const uint64_t s = utcMs / 1000u;
	if (s > 0xFFFFFFFFull) return false;
	rtc::rtc_time_t t;
	rtc::fromUnix((uint32_t)s, &t);
	if (!rtc::valid(t)) return false;
	*year = t.year;
	*month = t.month;
	*startUnix = monthStart(t.year, t.month);
	return true;
}

void monthPath(uint16_t year, uint8_t month, char* out, size_t cap) {
	snprintf(out, cap, "rain/%04u-%02u.bin", (unsigned)year, (unsigned)month);
}

void encodeHeader(const LogHeader& h, uint8_t out[kLogHeaderBytes]) {
	memcpy(out, "RAIN", 4);
	out[4] = h.version;
	out[5] = kLogHeaderBytes;
	put16(out + 6, h.tipUm);
	put16(out + 8, h.year);
	out[10] = h.month;
	out[11] = h.flags;
	put32(out + 12, h.startUnix);
}

bool decodeHeader(const uint8_t in[kLogHeaderBytes], LogHeader* h) {
	if (memcmp(in, "RAIN", 4) != 0 || in[4] != kLogVersion || in[5] != kLogHeaderBytes) return false;
	h->version = in[4];
	h->tipUm = get16(in + 6);
	h->year = get16(in + 8);
	h->month = in[10];
	h->flags = in[11];
	h->startUnix = get32(in + 12);
	if (h->month < 1 || h->month > 12 || h->year < 2000 || h->year > 2099) return false;
	return h->startUnix == monthStart(h->year, h->month);
}

bool saveTotal(iRainStore& store, uint32_t total) {
	uint8_t b[12];
	memcpy(b, "RTOT", 4);
	put32(b + 4, total);
	put32(b + 8, ~total);
	return store.save(kTotalPath, b, sizeof b);
}

bool loadTotal(iRainStore& store, uint32_t* total) {
	uint8_t b[12];
	if (store.load(kTotalPath, b, sizeof b) != (int32_t)sizeof b) return false;
	if (memcmp(b, "RTOT", 4) != 0 || get32(b + 4) != ~get32(b + 8)) return false;
	*total = get32(b + 4);
	return true;
}

// ---- writer ----

// Opens (or starts) the month's file. lastRel: its last record, or 0.
bool RainLogWriter::openMonth(uint16_t year, uint8_t month, uint32_t startUnix, uint32_t* lastRel) {
	char path[kLogPathCap];
	monthPath(year, month, path, sizeof path);
	if (!_store.open(path, true)) { ++_st.errors; return false; }
	const int32_t sz = _store.size();
	if (sz < 0) { ++_st.errors; _store.close(); return false; }
	*lastRel = 0;
	if (sz == 0) {
		LogHeader h = {kLogVersion, _tipUm, year, month, 0, startUnix};
		uint8_t b[kLogHeaderBytes];
		encodeHeader(h, b);
		if (!_store.append(b, sizeof b)) { ++_st.errors; _store.close(); return false; }
		++_st.files;
		return true;
	}
	uint8_t b[kLogHeaderBytes];
	LogHeader h;
	if (sz < kLogHeaderBytes || (sz - kLogHeaderBytes) % kLogRecordBytes != 0
		|| !_store.read(0, b, sizeof b)) {
		++_st.badFile; _store.close(); return false;
	}
	if (!decodeHeader(b, &h) || h.year != year || h.month != month) {
		++_st.badFile; _store.close(); return false;
	}
	if (sz > kLogHeaderBytes) {
		uint8_t r[kLogRecordBytes];
		if (!_store.read((uint32_t)sz - kLogRecordBytes, r, sizeof r)) { ++_st.errors; _store.close(); return false; }
		*lastRel = get32(r);
	}
	return true;
}

size_t RainLogWriter::write(const uint64_t* utcMs, size_t n) {
	size_t done = 0;
	while (done < n) {
		uint16_t year; uint8_t month; uint32_t start;
		if (!monthOf(utcMs[done], &year, &month, &start)) { ++_st.dropped; ++done; continue; }
		uint32_t last;
		if (!openMonth(year, month, start, &last)) return done;
		// This month's run, in chunks.
		const uint64_t startMs = (uint64_t)start * 1000u;
		size_t i = done, appended = 0;
		uint32_t clamped = 0, dropped = 0;
		bool ok = true;
		while (i < n && ok) {
			uint8_t k = 0;
			while (i < n && k < kChunk) {
				uint16_t y2; uint8_t m2; uint32_t s2;
				if (!monthOf(utcMs[i], &y2, &m2, &s2)) {
					// Dropped where it stands; keeps its place in the count.
					++dropped; ++i; continue;
				}
				if (y2 != year || m2 != month) break;
				uint32_t rel = (uint32_t)(utcMs[i] - startMs);
				if (rel < last) { rel = last; ++clamped; }
				last = rel;
				put32(_buf + k * kLogRecordBytes, rel);
				++k; ++i;
			}
			if (k == 0) break;
			ok = _store.append(_buf, (size_t)k * kLogRecordBytes);
			if (ok) appended += k;
			if (i < n && k < kChunk) break;    // next month
		}
		if (!ok || !_store.sync()) {
			++_st.errors;
			_store.close();
			return done;     // the whole run again (see the header on duplicates)
		}
		if (!_store.close()) { ++_st.errors; return done; }
		_st.written += (uint32_t)appended;
		_st.clamped += clamped;
		_st.dropped += dropped;
		done = i;
	}
	return done;
}

// ---- reader ----

bool RainLogReader::open(uint16_t year, uint8_t month) {
	close();
	char path[kLogPathCap];
	monthPath(year, month, path, sizeof path);
	if (!_store.open(path, false)) return false;
	const int32_t sz = _store.size();
	uint8_t b[kLogHeaderBytes];
	if (sz < kLogHeaderBytes || !_store.read(0, b, sizeof b) || !decodeHeader(b, &_h)
		|| _h.year != year || _h.month != month) {
		_store.close();
		return false;
	}
	_count = (uint32_t)(sz - kLogHeaderBytes) / kLogRecordBytes;   // a part record (never written) is ignored
	_open = true;
	return true;
}

void RainLogReader::close() {
	if (_open) _store.close();
	_open = false;
	_count = 0;
}

bool RainLogReader::rel(uint32_t i, uint32_t* ms) {
	uint8_t r[kLogRecordBytes];
	if (!_open || i >= _count || !_store.read(kLogHeaderBytes + i * kLogRecordBytes, r, sizeof r)) return false;
	*ms = get32(r);
	return true;
}

bool RainLogReader::at(uint32_t i, uint64_t* utcMs) {
	uint32_t ms;
	if (!rel(i, &ms)) return false;
	*utcMs = (uint64_t)_h.startUnix * 1000u + ms;
	return true;
}

bool RainLogReader::lowerBound(uint64_t utcMs, uint32_t* index) {
	if (!_open) return false;
	const uint64_t start = (uint64_t)_h.startUnix * 1000u;
	if (utcMs <= start) { *index = 0; return true; }
	const uint64_t want64 = utcMs - start;
	uint32_t lo = 0, hi = _count;
	if (want64 > 0xFFFFFFFFull) { *index = _count; return true; }
	const uint32_t want = (uint32_t)want64;
	while (lo < hi) {
		const uint32_t mid = lo + (hi - lo) / 2;
		uint32_t v;
		if (!rel(mid, &v)) return false;
		if (v < want) lo = mid + 1; else hi = mid;
	}
	*index = lo;
	return true;
}

bool RainLogReader::countBetween(uint64_t fromMs, uint64_t toMs, uint32_t* n) {
	uint32_t a, b;
	if (toMs < fromMs || !lowerBound(fromMs, &a) || !lowerBound(toMs, &b)) return false;
	*n = b - a;
	return true;
}

} // namespace rain
