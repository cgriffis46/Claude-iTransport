/*
 * xvl53l8cx.h
 *
 *  vl53l8cx for CMSIS-RTOS2: xvl53lmz (xvl53lmz.h) with the VL53L8CX's
 *  traits. The state machine is vl53l8cx's, unchanged; sleep() puts the
 *  thread to sleep and onInt()/reconfigure() wake it.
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

#ifndef XVL53L8CX_H_
#define XVL53L8CX_H_

#include "vl53l8cx.h"
#include "xvl53lmz.h"

namespace VL53 {

template <typename TTransport, uint8_t N = 1>
using xvl53l8cx = xvl53lmz<TTransport, vl53lmz_l8cx, N>;

} /* namespace VL53 */

#endif /* XVL53L8CX_H_ */
