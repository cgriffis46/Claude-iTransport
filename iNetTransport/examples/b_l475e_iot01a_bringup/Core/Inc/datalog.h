/*
 * datalog.h — the bring-up's data log (datalog.cpp): the board's readings
 * in a CSV file a day on the QSPI flash, served by the web server.
 */
#ifndef BRINGUP_DATALOG_H
#define BRINGUP_DATALOG_H

#include <stdint.h>

/* The log on flash_files() (needs LittleFS mounted); logs what it did.
 * false: no log this run. From the bring-up thread, after flash_start(). */
bool datalog_start();

/* A record when LOG_PERIOD_MS has passed (rssi: the module's, 0 without
 * one), then what is due written. The bring-up thread's loop, often. */
void datalog_poll(uint32_t nowMs, int32_t rssi);

/* For the web HMI's tags: read whole, 32 bits each. */
struct DatalogValues {
	bool on;             /* logging */
	uint32_t records;    /* on the flash */
	uint32_t waiting;    /* in RAM, not yet written */
	uint32_t dropped;    /* refused (no room while waiting) */
	uint32_t failures;   /* appends that failed (a full flash included) */
	uint32_t deleted;    /* old files removed for space */
	uint32_t freeKb;     /* at the last check */
};
DatalogValues datalog_values();
void datalog_stats();

#endif /* BRINGUP_DATALOG_H */
