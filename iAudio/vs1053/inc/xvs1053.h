/*
 * xvs1053.h
 *
 *  vs1053 for CMSIS-RTOS2 (FreeRTOS, or Zephyr's CMSIS-RTOS2 layer). The
 *  driver is vs1053's, unchanged. Only the two hooks differ: sleep() puts
 *  the thread to sleep, and wake(), called by the requests (play, stop,
 *  volume...) and by onDreqFromIsr() from DREQ's rising edge if it is
 *  wired to an interrupt, wakes it again.
 *
 *      xvs1053 player(param, sci, sdi);
 *      for(;;){ player.main(HAL_GetTick()); }   // its own thread
 *
 *  Give the driver its own thread, created with osThreadNew(). sleep() is
 *  in ms, turned into kernel ticks; nowMs must be in ms too.
 */

#ifndef XVS1053_H_
#define XVS1053_H_

#include "cmsis_os2.h"
#include "vs1053.h"

class xvs1053 : public vs1053 {
public:
	using vs1053::vs1053;

protected:
	// The thread is noted first and the pending work checked second: a
	// wake-up before the check is seen by it, one after it sets the flag
	// and ends the wait at once.
	void sleep(uint32_t ms) override {
		_thread = osThreadGetId();
		if (!this->workPending()) {
			osThreadFlagsWait(kWakeFlag, osFlagsWaitAny, msToTicks(ms));
		}
	}

	void wake() override {
		osThreadId_t t = _thread;
		if (t != nullptr) osThreadFlagsSet(t, kWakeFlag);
	}

private:
	// Not used by the other x* drivers (0x00100000..0x00800000,
	// 0x01000000..0x20000000) or FreeRtosTransport (0x40000000), which may
	// share the thread.
	static const uint32_t kWakeFlag = 0x00080000u;

	// Rounded up, at least a tick.
	static uint32_t msToTicks(uint32_t ms) {
		const uint32_t hz = osKernelGetTickFreq();
		const uint64_t t = ((uint64_t)ms * hz + 999u) / 1000u;
		return t == 0 ? 1u : (uint32_t)t;
	}

	osThreadId_t volatile _thread = nullptr;
};

#endif /* XVS1053_H_ */
