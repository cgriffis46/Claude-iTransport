/*
 * Stand-in for the real cmsis_os2.h so xvl53l8cx.h builds on a host.
 * One thread; a wait only records what it was asked for and returns
 * at once (the test's loop moves time on).
 */
#ifndef CMSIS_OS2_STUB_H_
#define CMSIS_OS2_STUB_H_

#include <stdint.h>
#include <vector>

typedef void* osThreadId_t;
#define osFlagsWaitAny      0x00000000U
#define osFlagsErrorTimeout 0xFFFFFFFEU

struct SimOs {
	uint32_t flags = 0;
	uint32_t tickFreq = 1000;
	std::vector<uint32_t> waits;	// ticks asked for, waits that blocked
	int sets = 0;
};
extern SimOs g_os;
static int g_thread;

inline osThreadId_t osThreadGetId(void) { return &g_thread; }
inline uint32_t osKernelGetTickFreq(void) { return g_os.tickFreq; }
inline uint32_t osThreadFlagsSet(osThreadId_t, uint32_t f) { ++g_os.sets; return g_os.flags |= f; }
inline uint32_t osThreadFlagsWait(uint32_t f, uint32_t, uint32_t ticks) {
	const uint32_t got = g_os.flags & f;
	if (got == 0) { g_os.waits.push_back(ticks); return osFlagsErrorTimeout; }
	g_os.flags &= ~f;
	return got;
}

#endif
