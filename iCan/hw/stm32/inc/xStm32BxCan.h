/*
 * xStm32BxCan.h
 *
 *  Stm32BxCan for CMSIS-RTOS2 (FreeRTOS). The driver is Stm32BxCan's,
 *  unchanged. Only the two hooks differ: sleep() puts the thread to sleep,
 *  and wake(), called from the CAN interrupts and from send(), start() and
 *  stop(), wakes it again.
 *
 *      xStm32BxCan can(&hcan1);
 *      can.start(can::defaultConfig(500000));
 *      for(;;){ can.main(HAL_GetTick()); }   // its own thread
 *
 *  Give the driver its own thread, created with osThreadNew(). The CAN
 *  interrupts must be allowed to call the RTOS (priority numerically at or
 *  above configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY; CubeMX's FreeRTOS
 *  default is 5).
 */

#ifndef XSTM32_BXCAN_H_
#define XSTM32_BXCAN_H_

#include "cmsis_os2.h"
#include "Stm32BxCan.h"

class xStm32BxCan : public Stm32BxCan {
public:
	using Stm32BxCan::Stm32BxCan;

protected:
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
	// Not xmcp2515's (0x02000000), the radios' or FreeRtosTransport's.
	static const uint32_t kWakeFlag = 0x01000000u;

	static uint32_t msToTicks(uint32_t ms) {
		const uint32_t hz = osKernelGetTickFreq();
		const uint64_t t = ((uint64_t)ms * hz + 999u) / 1000u;
		return t == 0 ? 1u : (uint32_t)t;
	}

	osThreadId_t volatile _thread = nullptr;
};

#endif /* XSTM32_BXCAN_H_ */
