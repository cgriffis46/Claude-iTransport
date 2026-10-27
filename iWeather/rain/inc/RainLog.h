/*
 * RainLog.h
 *
 *  Every tip, kept: one file a month (UTC), "rain/2026-10.bin":
 *
 *    header, 16 bytes, little-endian:
 *      0  "RAIN"
 *      4  version (1)
 *      5  header size (16)
 *      6  bucket, micrometres a tip (254 = 0.01")
 *      8  year
 *     10  month 1..12
 *     11  flags (0)
 *     12  the month's start, Unix seconds
 *    then one record a tip, 4 bytes: ms since the month's start (a 31 day
 *    month is 2.68e9 ms, inside 32 bits), never decreasing.
 *
 *  A 12" day is 1200 tips, 4.8 KB; a 50" year about 20 KB. Fixed records
 *  in time order let a reader find a time by binary search
 *  (RainLogReader::lowerBound) without reading the whole month.
 *
 *  RainLogWriter::write() takes tips as UTC ms, splits them by month,
 *  opens the month's file (writing its header if new), appends them and
 *  syncs, then closes it: once per batch (a minute or 32 tips), so a
 *  reader can open the same store between batches. A file whose header
 *  isn't ours, or whose length isn't whole records, is left alone and
 *  the write fails (badFile): nothing is ever overwritten. A tip earlier
 *  than the file's last record (the clock was set back) is written as
 *  that last time, so the order holds, and counted (clamped). Tips
 *  outside 2000..2099 are dropped and counted.
 *
 *  If a sync fails after the data reached the file system, the same
 *  tips may be written again by the retry (a duplicate, never a gap).
 *
 *  The total file ("rain/total", 12 bytes: "RTOT", total, ~total) keeps
 *  the tip counter across a power cut: saveTotal()/loadTotal().
 */

#ifndef RAIN_LOG_H_
#define RAIN_LOG_H_

#include <stddef.h>
#include <stdint.h>
#include "iRainStore.h"

namespace rain {

static const uint8_t  kLogVersion = 1;
static const uint8_t  kLogHeaderBytes = 16;
static const uint8_t  kLogRecordBytes = 4;
static const uint16_t kTipMicrometres = 254;     // 0.01 inch
static const size_t   kLogPathCap = 24;
static const char* const kTotalPath = "rain/total";

struct LogHeader {
	uint8_t  version;
	uint16_t tipUm;
	uint16_t year;
	uint8_t  month;
	uint8_t  flags;
	uint32_t startUnix;
};

// The month holding utcMs (2000..2099), its start in Unix seconds. False
// outside that range.
bool monthOf(uint64_t utcMs, uint16_t* year, uint8_t* month, uint32_t* startUnix);
// "rain/2026-10.bin"
void monthPath(uint16_t year, uint8_t month, char* out, size_t cap);
void encodeHeader(const LogHeader& h, uint8_t out[kLogHeaderBytes]);
// False if it isn't a version 1 rain log header.
bool decodeHeader(const uint8_t in[kLogHeaderBytes], LogHeader* h);

bool saveTotal(iRainStore& store, uint32_t total);
bool loadTotal(iRainStore& store, uint32_t* total);

struct LogWriterStats {
	uint32_t written;      // records appended and synced
	uint32_t clamped;      // written as the previous record's time
	uint32_t dropped;      // outside 2000..2099
	uint32_t errors;       // store failures
	uint32_t badFile;      // a month file that isn't ours
	uint32_t files;        // month files started
};

class RainLogWriter {
public:
	static const uint8_t kChunk = 32;   // records appended in one call

	explicit RainLogWriter(iRainStore& store, uint16_t tipUm = kTipMicrometres)
		: _store(store), _tipUm(tipUm) {}

	// Tips in UTC ms, oldest first. Returns how many were dealt with
	// (written, clamped or dropped), from the front: on a store failure
	// the rest are left for the caller to try again.
	size_t write(const uint64_t* utcMs, size_t n);

	const LogWriterStats& stats() const { return _st; }

private:
	bool openMonth(uint16_t year, uint8_t month, uint32_t startUnix, uint32_t* lastRel);

	iRainStore& _store;
	const uint16_t _tipUm;
	uint8_t _buf[kChunk * kLogRecordBytes];
	LogWriterStats _st = {};
};

// One month's tips, read back. Shares the store with the writer (same
// thread); close() before the writer's next batch.
class RainLogReader {
public:
	explicit RainLogReader(iRainStore& store) : _store(store) {}

	// False if the month has no file, or it isn't a rain log.
	bool open(uint16_t year, uint8_t month);
	void close();

	const LogHeader& header() const { return _h; }
	uint32_t count() const { return _count; }
	bool at(uint32_t i, uint64_t* utcMs);
	// The first record at or after utcMs (count() if none).
	bool lowerBound(uint64_t utcMs, uint32_t* index);
	// Tips in [fromMs, toMs).
	bool countBetween(uint64_t fromMs, uint64_t toMs, uint32_t* n);

private:
	bool rel(uint32_t i, uint32_t* ms);

	iRainStore& _store;
	LogHeader _h = {};
	uint32_t _count = 0;
	bool _open = false;
};

} // namespace rain

#endif /* RAIN_LOG_H_ */
