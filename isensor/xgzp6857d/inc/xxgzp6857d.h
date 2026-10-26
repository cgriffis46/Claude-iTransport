/*
 * xxgzp6857d.h
 *
 *  xgzp6857d in a CMSIS-RTOS2 thread: sleep() gives up the CPU with
 *  osDelay(). Call main() from the thread's loop:
 *
 *      for (;;) dip.main(osKernelGetTickCount());
 *
 *  sleep() is asked for ms and osDelay() takes ticks: the same at a
 *  1 kHz tick (an ESP-IDF application sets CONFIG_FREERTOS_HZ=1000).
 */

#ifndef XXGZP6857D_H_
#define XXGZP6857D_H_

#include "cmsis_os2.h"
#include "xgzp6857d.h"

namespace XGZP6857D {

template <typename TTransport>
class xxgzp6857d : public xgzp6857d<TTransport> {
public:
	using xgzp6857d<TTransport>::xgzp6857d;

protected:
	void sleep(uint32_t ms) override { osDelay(ms); }
};

} /* namespace XGZP6857D */

#endif /* XXGZP6857D_H_ */
