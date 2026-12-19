/*
 * xvl53lmz.h
 *
 *  vl53lmz (vl53l8cx, vl53l7cx) for CMSIS-RTOS2 (FreeRTOS, or Zephyr's
 *  CMSIS-RTOS2 layer); xvl53l8cx.h and xvl53l7cx.h name it for each chip.
 *  The state machine is vl53lmz's, unchanged. Only the two hooks differ:
 *  sleep() puts the thread to sleep, and wake(), called from onInt() in
 *  INT's interrupt and from reconfigure(), wakes it, so a frame is read
 *  as soon as the sensor has it.
 *
 *      xvl53l8cx<Stm32HalSpiBlockTransport, 2> tof(param, &hspi1, TOF_CS_GPIO_Port, TOF_CS_Pin, spi1Mutex);
 *      // INT's EXTI callback (falling edge): tof.onInt();
 *      for(;;){ tof.main(osKernelGetTickCount()); }   // its own thread
 *
 *  Give the sensor its own thread, created with osThreadNew(); start-up
 *  sends 86 KB of firmware, so give the bus time (a few hundred ms at a
 *  few MHz). reconfigure() may be called from another thread. sleep() is
 *  in ms, turned into kernel ticks; nowMs must be in ms too (on Zephyr
 *  k_uptime_get_32(), not osKernelGetTickCount()).
 */

#ifndef XVL53LMZ_H_
#define XVL53LMZ_H_

#include "cmsis_os2.h"
#include "vl53lmz.h"

namespace VL53 {

template <typename TTransport, typename TChip, uint8_t N = 1>
class xvl53lmz : public vl53lmz<TTransport, TChip, N> {
public:
	using vl53lmz<TTransport, TChip, N>::vl53lmz;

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
	// Not xvl53l0x's (0x00200000), xvl53l1x's (0x00400000), xteseo's
	// (0x00800000), xStm32BxCan's (0x01000000), xmcp2515's (0x02000000),
	// the radios' (0x04000000..0x20000000) or FreeRtosTransport's
	// (0x40000000), which may share the thread.
	static const uint32_t kWakeFlag = 0x00100000u;

	// Rounded up, at least a tick.
	static uint32_t msToTicks(uint32_t ms) {
		const uint32_t hz = osKernelGetTickFreq();
		const uint64_t t = ((uint64_t)ms * hz + 999u) / 1000u;
		return t == 0 ? 1u : (uint32_t)t;
	}

	osThreadId_t volatile _thread = nullptr;
};

} /* namespace VL53 */

#endif /* XVL53LMZ_H_ */
