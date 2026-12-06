/*
 * xhts221.h
 *
 *  hts221 in a CMSIS-RTOS2 thread: sleep() gives up the CPU with
 *  osDelay(). Call main() from the thread's loop:
 *
 *      for (;;) rh.main(osKernelGetTickCount());
 *
 *  sleep() is asked for ms and osDelay() takes ticks: the same at a
 *  1 kHz tick.
 */

#ifndef XHTS221_H_
#define XHTS221_H_

#include "cmsis_os2.h"
#include "hts221.h"

namespace HTS221 {

template <typename TTransport>
class xhts221 : public hts221<TTransport> {
public:
	using hts221<TTransport>::hts221;

protected:
	void sleep(uint32_t ms) override { osDelay(ms); }
};

} /* namespace HTS221 */

#endif /* XHTS221_H_ */
