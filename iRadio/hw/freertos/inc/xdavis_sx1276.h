/*
 * xdavis_sx1276.h
 *
 *  The Davis receiver on an RFM95W (SX1276, FSK mode) in its own FreeRTOS
 *  task: xdavis<davis_sx1276<TTransport>>. Queues, log, commands and the
 *  wake-ups are xdavis's (xdavis.h), shared with xdavis_rfm69.
 *
 *      davis_sx1276_param_t p = davis_sx1276_default_param();
 *      p.dio0_interrupt = true;
 *      p.dio2_interrupt = true;
 *      static xdavis_sx1276<Stm32HalSPITransport> radio(p, &hspi3, RFM_CS_GPIO_Port, RFM_CS_Pin, spi3Mutex);
 *      radio.start();
 *
 *      void HAL_GPIO_EXTI_Callback(uint16_t pin) {
 *          if (pin == RFM_DIO0_Pin) radio.onDio0FromISR();
 *          if (pin == RFM_DIO2_Pin) radio.onDio2FromISR();
 *      }
 */

#ifndef XDAVIS_SX1276_H_
#define XDAVIS_SX1276_H_

#include "davis_sx1276.h"
#include "xdavis.h"

namespace DAVIS {

template <typename TTransport>
using xdavis_sx1276 = xdavis<davis_sx1276<TTransport>>;

} /* namespace DAVIS */

#endif /* XDAVIS_SX1276_H_ */
