/*
 * clock.h — the bring-up's time of day (clock.cpp): the RTC, set from the
 * Date header of an HTTP answer (the ISM43362 gives no time).
 */
#ifndef BRINGUP_CLOCK_H
#define BRINGUP_CLOCK_H

#include <stdint.h>

class xNetInterface;

/* The RTC (board_rtc_init()) and its lock; logs what it found. From the
 * bring-up thread, before anything reads the time. */
void clock_start();

/* A thread that sets the RTC from TIME_URL's Date header: at once, then
 * every TIME_SYNC_MS (every TIME_RETRY_MS until the first). */
void clock_sync_start(xNetInterface &net);

/* UTC seconds since 1970; false while the time isn't known (the RTC never
 * set since it last lost power) or it couldn't be read. Any thread. */
bool clock_utc(uint32_t *utc);

/* For the web HMI's tags and the statistics line: read whole, 32 bits each. */
struct ClockValues {
	bool known;          /* clock_utc() would answer */
	bool lse;            /* on the crystal (else the LSI, about 1 %) */
	uint32_t syncs;      /* Date headers taken */
	uint32_t failures;   /* attempts without one */
	int32_t lastStepS;   /* what the last one moved the RTC by, s (0 the first time) */
	uint32_t lastSync;   /* UTC of the last one */
};
ClockValues clock_values();
void clock_stats();

#endif /* BRINGUP_CLOCK_H */
