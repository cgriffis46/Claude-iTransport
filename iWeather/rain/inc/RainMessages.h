/*
 * RainMessages.h
 *
 *  What the rain node and the gateway say to each other, as MeshCore
 *  group data (meshcore::Node::sendGroupData) on a private channel.
 *  Little-endian, versioned, fixed size. Data types from MeshCore's
 *  development range FF00-FFFF (MeshMessages.h); not allocated by
 *  MeshCore, so another project on the same channel could use them: keep
 *  the channel private.
 *
 *  Report (node -> gateway, 0xFF52), 20 bytes:
 *     0  version (1)
 *     1  flags: 1 time valid, 2 log store failing, 4 tips lost from the
 *        log (RAM full), 8 RTC lost its time
 *     2  sequence (wraps)
 *     4  tip total: never goes back; the gateway works in differences, so
 *        lost reports lose no rain
 *     8  the node's time, Unix seconds (0 if unknown)
 *    12  rain rate now, 0.01 in/hr
 *    14  peak rate since the last report, 0.01 in/hr
 *    16  battery, mV (0 unknown)
 *    18  bounces rejected (saturates at 65535)
 *
 *  Time sync (gateway -> node, 0xFF54), 10 bytes:
 *     0  version (1)
 *     1  flags (0)
 *     2  UTC, ms since 1970, when the gateway queued it
 *  It reaches the node late by the queue's wait (listen before talk can
 *  hold a packet up to 4 s) plus the air time, so the node steps its
 *  clock only when it is further off than stepMs (2 s): finer than that
 *  the external RTC keeps better time. Group packets are authenticated
 *  only by the channel key (a 2 byte MAC): anyone holding it can set the
 *  node's clock or forge reports.
 */

#ifndef RAIN_MESSAGES_H_
#define RAIN_MESSAGES_H_

#include <stdint.h>

namespace rain {

static const uint16_t kReportDataType = 0xFF52;
static const uint16_t kTimeSyncDataType = 0xFF54;
static const uint8_t  kMessageVersion = 1;
static const uint8_t  kReportBytes = 20;
static const uint8_t  kTimeSyncBytes = 10;

enum ReportFlags : uint8_t {
	report_time_valid = 0x01,
	report_log_failing = 0x02,
	report_log_lost = 0x04,
	report_rtc_lost = 0x08
};

struct Report {
	uint8_t  flags;
	uint16_t seq;
	uint32_t total;
	uint32_t unixTime;
	uint16_t rate;         // 0.01 in/hr
	uint16_t peakRate;
	uint16_t batteryMv;
	uint16_t bounces;
};

void encodeReport(const Report& r, uint8_t out[kReportBytes]);
// False if too short or another version.
bool decodeReport(const uint8_t* in, uint8_t len, Report* r);

void encodeTimeSync(uint64_t utcMs, uint8_t out[kTimeSyncBytes]);
bool decodeTimeSync(const uint8_t* in, uint8_t len, uint64_t* utcMs);

// Should a time sync step the node's clock? Yes if the node has no time,
// or its time (localUtcMs, when the sync was heard) is more than stepMs
// away from the sync's.
inline bool timeSyncSteps(bool localValid, uint64_t localUtcMs, uint64_t syncUtcMs, uint32_t stepMs = 2000) {
	if (!localValid) return true;
	const uint64_t d = localUtcMs > syncUtcMs ? localUtcMs - syncUtcMs : syncUtcMs - localUtcMs;
	return d > stepMs;
}

} // namespace rain

#endif /* RAIN_MESSAGES_H_ */
