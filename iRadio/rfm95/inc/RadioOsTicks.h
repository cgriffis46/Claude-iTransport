#pragma once
// Milliseconds as CMSIS-RTOS2 kernel ticks, for the radios' thread loops
// (xrfm95, xsx126x, xLoRaWanMac, xMeshNode). osThreadFlagsWait() takes
// ticks: the same as ms at FreeRTOS's usual 1 kHz tick, but Zephyr's
// CMSIS-RTOS2 layer runs at CONFIG_SYS_CLOCK_TICKS_PER_SEC, 32768 on an
// nRF52, where a 1 "ms" wait would round down to none. Rounded up, so a
// wait is never shorter than asked.

#include <stdint.h>
#include "cmsis_os2.h"

inline uint32_t radioMsToTicks(uint32_t ms) {
	const uint32_t hz = osKernelGetTickFreq();
	if (hz == 1000u || hz == 0u) return ms;
	return (uint32_t)(((uint64_t)ms * hz + 999u) / 1000u);
}
