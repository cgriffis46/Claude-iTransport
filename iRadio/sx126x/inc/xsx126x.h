/*
 * xsx126x.h
 *
 *  sx126x for CMSIS-RTOS2 (FreeRTOS, or Zephyr's CMSIS-RTOS2 layer). The
 *  driver is sx126x's, unchanged. Only the two hooks differ: sleep() puts
 *  the thread to sleep, and wake(), called from onDio1() in DIO1's
 *  interrupt, wakes it again, so a TxDone or RxDone is handled at once
 *  rather than at the next poll.
 *
 *      xsx126x<Stm32HalSpiBlockTransport> radio(param, &hspi1, LORA_CS_GPIO_Port, LORA_CS_Pin, spi1Mutex);
 *      // in the EXTI callback: radio.onDio1(HAL_GetTick());
 *
 *      for(;;){ radio.main(nowMs); }
 *
 *  A transport whose transfers finish in an interrupt can end the wait
 *  for them sooner by calling wakeFromIsr() from there; the Zephyr SPI
 *  transport takes wakeFromIsr(void*) as its completion hook, with the
 *  radio's address as ctx. Otherwise a transfer waits out a 1 ms sleep.
 *
 *  Give the radio its own thread, created with osThreadNew() (Zephyr's
 *  osThreadGetId() knows only those), call main() and make requests from
 *  it. The interrupts must be allowed to call the RTOS. sleep() is in ms,
 *  turned into kernel ticks (RadioOsTicks.h); nowMs must be in ms too
 *  (on Zephyr k_uptime_get_32(), not osKernelGetTickCount()).
 */

#ifndef XSX126X_H_
#define XSX126X_H_

#include "cmsis_os2.h"
#include "RadioOsTicks.h"
#include "sx126x.h"

template <typename TTransport>
class xsx126x : public sx126x<TTransport> {
public:
	using sx126x<TTransport>::sx126x;

	// Interrupt context: end the thread's sleep.
	void wakeFromIsr() { wake(); }
	static void wakeFromIsr(void* self) { static_cast<xsx126x*>(self)->wake(); }

protected:
	// The thread is noted first and the pending interrupt checked second:
	// an interrupt before the check is seen by it, one after it sets the
	// flag and ends the wait at once.
	void sleep(uint32_t ms) override {
		_thread = osThreadGetId();
		if (!this->irqPending()) {
			osThreadFlagsWait(kWakeFlag, osFlagsWaitAny, radioMsToTicks(ms));
		}
	}

	void wake() override {
		osThreadId_t t = _thread;
		if (t != nullptr) osThreadFlagsSet(t, kWakeFlag);
	}

private:
	// Not xrfm95's (0x04000000), xLoRaWanMac's (0x08000000), xMeshNode's
	// (0x10000000) or FreeRtosTransport's (0x40000000), which may share
	// the thread.
	static const uint32_t kWakeFlag = 0x20000000u;

	osThreadId_t volatile _thread = nullptr;
};

#endif /* XSX126X_H_ */
