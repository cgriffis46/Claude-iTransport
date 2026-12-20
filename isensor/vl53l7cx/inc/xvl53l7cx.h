/*
 * xvl53l7cx.h
 *
 *  vl53l7cx for CMSIS-RTOS2: xvl53lmz (isensor/vl53l8cx/inc/xvl53lmz.h)
 *  with the VL53L7CX's traits. sleep() puts the thread to sleep and
 *  onInt()/reconfigure() wake it.
 *
 *      xvl53l7cx<Stm32HalI2cBlockTransport, 1> tof(param, &hi2c1, 0x29, i2c1Mutex);
 *      // INT's EXTI callback (falling edge): tof.onInt();
 *      for(;;){ tof.main(osKernelGetTickCount()); }   // its own thread
 *
 *  Start-up sends 86 KB of firmware over I2C (about 1 s at 1 MHz): give the
 *  sensor its own thread, and don't share its bus with anything in a hurry.
 */

#ifndef XVL53L7CX_H_
#define XVL53L7CX_H_

#include "vl53l7cx.h"
#include "xvl53lmz.h"

namespace VL53 {

template <typename TTransport, uint8_t N = 1>
using xvl53l7cx = xvl53lmz<TTransport, vl53lmz_l7cx, N>;

} /* namespace VL53 */

#endif /* XVL53L7CX_H_ */
