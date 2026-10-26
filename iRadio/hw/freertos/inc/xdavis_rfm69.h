/*
 * xdavis_rfm69.h
 *
 *  The Davis receiver on an RFM69 in its own FreeRTOS task:
 *  xdavis<davis_rfm69<TTransport>>. Queues, log, commands and the DIO0
 *  wake-up are xdavis's (xdavis.h), shared with xdavis_sx1276.
 *
 *      static xdavis_rfm69<Stm32HalSPITransport> radio(param, &hspi1, RFM_CS_GPIO_Port, RFM_CS_Pin, spi1Mutex);
 *      radio.start();
 */

#ifndef XDAVIS_RFM69_H_
#define XDAVIS_RFM69_H_

#include "davis_rfm69.h"
#include "xdavis.h"

namespace DAVIS {

template <typename TTransport>
using xdavis_rfm69 = xdavis<davis_rfm69<TTransport>>;

} /* namespace DAVIS */

#endif /* XDAVIS_RFM69_H_ */
