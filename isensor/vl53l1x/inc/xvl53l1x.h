/*
 * xvl53l1x.h
 *
 *  vl53l1x (VL53L1X, VL53L4CD) for CMSIS-RTOS2 (FreeRTOS, or Zephyr's
 *  CMSIS-RTOS2 layer). The state machine is vl53l1x's, unchanged. Only
 *  the two hooks differ: sleep() puts the thread to sleep, and wake(),
 *  called from onInt() in GPIO1's interrupt and from reconfigure(),
 *  wakes it, so a result is read as soon as the chip has it.
 *
 *      xvl53l1x<Stm32HalI2CTransport> tof(param, &hi2c1, VL53_I2C_ADDR, i2c1Mutex);
 *      // GPIO1's EXTI callback (falling edge: GPIO1 is open drain,
 *      // active low on the L4CD's default, high on the L1X's):
 *      //     tof.onInt();
 *      for(;;){ tof.main(osKernelGetTickCount()); }   // its own thread
 *
 *  Give the sensor its own thread, created with osThreadNew().
 *  reconfigure() may be called from another thread. sleep() is in ms,
 *  turned into kernel ticks; nowMs must be in ms too (on Zephyr
 *  k_uptime_get_32(), not osKernelGetTickCount()).
 */

#ifndef XVL53L1X_H_
#define XVL53L1X_H_

#include "cmsis_os2.h"
#include "vl53l1x.h"

namespace VL53 {

template <typename TTransport>
class xvl53l1x : public vl53l1x<TTransport> {
public:
	using vl53l1x<TTransport>::vl53l1x;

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
	// Not xteseo's (0x00800000), xStm32BxCan's (0x01000000), xmcp2515's
	// (0x02000000), the radios' (0x04000000..0x20000000) or
	// FreeRtosTransport's (0x40000000), which may share the thread.
	static const uint32_t kWakeFlag = 0x00400000u;

	// Rounded up, at least a tick.
	static uint32_t msToTicks(uint32_t ms) {
		const uint32_t hz = osKernelGetTickFreq();
		const uint64_t t = ((uint64_t)ms * hz + 999u) / 1000u;
		return t == 0 ? 1u : (uint32_t)t;
	}

	osThreadId_t volatile _thread = nullptr;
};

} /* namespace VL53 */

#endif /* XVL53L1X_H_ */
