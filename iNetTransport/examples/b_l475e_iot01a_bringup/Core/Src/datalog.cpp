/*
 * datalog.cpp — the bring-up's data log: every LOG_PERIOD_MS a record of
 * the HTS221's temperature and humidity, the LPS22HB's pressure and its own
 * temperature, the free heap and the Wi-Fi RSSI, into CSV files a day
 * (CsvDayLog) under /www/log on LittleFS, through flash.cpp's
 * HttpLittleFsFiles, so the web server lists (/logs) and downloads them.
 *
 * The time is the RTC's (clock.cpp) once set from an HTTP Date header;
 * before that, records carry the start number and uptime only and go to a
 * file of their own start ("b00042.csv"). Records are written ten at a time
 * (LOG_FLUSH_RECORDS) or after LOG_FLUSH_MS: a power cut loses at most
 * those. Everything here runs in the bring-up thread: CsvDayLog isn't
 * thread safe, and LittleFS's lock keeps the web server's readers apart.
 */

#include <math.h>
#include "cmsis_os2.h"
#include "FreeRTOS.h"
#include "config.h"
#include "log.h"
#include "clock.h"
#include "datalog.h"
#include "flash.h"
#include "sensors.h"
#if BRINGUP_LOG
#include "CsvDayLog.h"
#include "HttpLittleFsFiles.h"
#include "ram2.h"
#endif

namespace {

#if BRINGUP_LOG
const CsvDayLog::Column kColumns[] = {
	{"t_c", 2},       // HTS221
	{"rh_pct", 1},    // HTS221
	{"p_hpa", 2},     // LPS22HB
	{"lps_t_c", 2},   // LPS22HB's own
	{"heap", 0},      // FreeRTOS heap free, bytes
	{"rssi", 0},      // the Wi-Fi module's, dBm
};
constexpr size_t kColumnCount = sizeof kColumns / sizeof kColumns[0];

// 32 records waiting at most: LOG_FLUSH_RECORDS (10) plus room for a
// download or a full flash holding the appends off a while.
using Log = CsvDayLogBuffers<32, kColumnCount, 2048>;
Log *g_log = nullptr;
uint32_t g_last = 0;
bool g_first = true;
uint32_t g_reported = 0;   // stats().failures last said on the log
#endif

} // namespace

bool datalog_start() {
#if BRINGUP_LOG
	HttpLittleFsFiles *files = flash_files();
	if (files == nullptr) {
		log_printf("[log] no file system: no data log this run");
		return false;
	}
	CsvDayLog::Config c;
	c.dir = "/log";   // under the files' /www: http://<board>/log/<name>
	c.columns = kColumns;
	c.columnCount = kColumnCount;
	c.boot = static_cast<uint16_t>(flash_values().boots);
	c.dayOffsetS = LOG_DAY_OFFSET_S;
	c.flushRecords = LOG_FLUSH_RECORDS;
	c.flushMs = LOG_FLUSH_MS;
	c.minFreeBytes = LOG_MIN_FREE_KB * 1024u;
	RAM2_BSS static Log log(*files, c);
	const uint32_t now = osKernelGetTickCount();
	if (!log.begin(now)) {
		log_printf("[log] the log's configuration was refused: no data log");
		return false;
	}
	g_log = &log;
	g_last = now;
	log_printf("[log] a record every %lu s into /www/log (a CSV file a day, UTC%+ld s), %u records an append",
	           static_cast<unsigned long>(LOG_PERIOD_MS / 1000), static_cast<long>(LOG_DAY_OFFSET_S),
	           static_cast<unsigned>(LOG_FLUSH_RECORDS));
	return true;
#else
	log_printf("[log] built without LittleFS: no data log");
	return false;
#endif
}

void datalog_poll(uint32_t nowMs, int32_t rssi) {
#if BRINGUP_LOG
	if (g_log == nullptr) return;
	// The first record a period after the start, so the sensors have read.
	if (nowMs - g_last >= LOG_PERIOD_MS) {
		g_last += LOG_PERIOD_MS;
		if (nowMs - g_last >= LOG_PERIOD_MS) g_last = nowMs;   // fell behind (a long flash wait): start again from now
		const SensorValues s = sensors_values();
		uint32_t utc = 0;
		if (!clock_utc(&utc)) utc = 0;
		const float v[kColumnCount] = {
			s.tempC, s.humidityPct, s.pressureHpa, s.lpsTempC,
			static_cast<float>(xPortGetFreeHeapSize()),
			rssi != 0 ? static_cast<float>(rssi) : NAN,
		};
		if (!g_log->add(nowMs, utc, v)) {
			log_printf("[log] a record dropped: %u waiting, none written lately", static_cast<unsigned>(g_log->waiting()));
		}
	}
	const uint64_t freeBefore = g_log->stats().freeBytes;
	const uint32_t appends = g_log->stats().appends;
	g_log->poll(nowMs);
	const CsvDayLog::Stats &st = g_log->stats();
	if (st.freeBytes != freeBefore) flash_note_free(st.freeBytes);
	if (g_first && st.appends != appends) {
		g_first = false;
		log_printf("[log] first records written to %s", g_log->lastFile());
	}
	if (st.failures != g_reported) {
		g_reported = st.failures;
		log_printf("[log] an append failed (%lu so far, %lu with the flash full); retried", static_cast<unsigned long>(st.failures),
		           static_cast<unsigned long>(st.full));
	}
#else
	(void)nowMs;
	(void)rssi;
#endif
}

DatalogValues datalog_values() {
	DatalogValues v = {};
#if BRINGUP_LOG
	if (g_log == nullptr) return v;
	const CsvDayLog::Stats &s = g_log->stats();
	v.on = true;
	v.records = s.written;
	v.waiting = static_cast<uint32_t>(g_log->waiting());
	v.dropped = s.dropped;
	v.failures = s.failures;
	v.deleted = s.deleted;
	v.freeKb = static_cast<uint32_t>(s.freeBytes / 1024);
#endif
	return v;
}

void datalog_stats() {
#if BRINGUP_LOG
	if (g_log == nullptr) return;
	const CsvDayLog::Stats &s = g_log->stats();
	log_printf("[stats] log: %lu records written, %u waiting, %lu dropped, %lu appends (%lu busy, %lu failed, %lu full), "
	           "%lu files removed, %lu KB free, last %s",
	           static_cast<unsigned long>(s.written), static_cast<unsigned>(g_log->waiting()),
	           static_cast<unsigned long>(s.dropped), static_cast<unsigned long>(s.appends),
	           static_cast<unsigned long>(s.busy), static_cast<unsigned long>(s.failures),
	           static_cast<unsigned long>(s.full), static_cast<unsigned long>(s.deleted),
	           static_cast<unsigned long>(s.freeBytes / 1024), g_log->lastFile()[0] ? g_log->lastFile() : "(none yet)");
#endif
}
