/*
 * main.h: the HAL for l475_davis_iss (as CubeMX's main.h is for the
 * itransport STM32 classes, which include it), and the board's pins.
 *
 * B-L475E-IOT01A (MB1297): the SPSGRF-915 module (SPIRIT1, 50 MHz crystal)
 * on SPI3, its pins as ST's SubGhz example (STM32CubeL4,
 * Projects/B-L475E-IOT01A/Applications/SubGhz/Common/spsgrf_io.h); the
 * ST-LINK's virtual COM port on USART1 and LED2 as ST's BSP
 * (stm32l475e_iot01.h), and I2C2 as the BSP. Not checked against the board's schematic.
 */
#ifndef MAIN_H_
#define MAIN_H_

#include "stm32l4xx_hal.h"

#define RADIO_SCK_PORT   GPIOC     /* SPI3, AF6 */
#define RADIO_SCK_PIN    GPIO_PIN_10
#define RADIO_MISO_PIN   GPIO_PIN_11
#define RADIO_MOSI_PIN   GPIO_PIN_12
#define RADIO_CS_PORT    GPIOB
#define RADIO_CS_PIN     GPIO_PIN_5
#define RADIO_SDN_PORT   GPIOB     /* high: shut down */
#define RADIO_SDN_PIN    GPIO_PIN_15
#define RADIO_IRQ_PORT   GPIOE     /* the SPIRIT1's GPIO3 as nIRQ, falling edge */
#define RADIO_IRQ_PIN    GPIO_PIN_5
#define RADIO_IRQ_IRQn   EXTI9_5_IRQn

#define VCP_PORT         GPIOB     /* USART1, AF7: the ST-LINK's virtual COM port */
#define VCP_TX_PIN       GPIO_PIN_6
#define VCP_RX_PIN       GPIO_PIN_7

#define I2C2_PORT        GPIOB     /* I2C2, AF4: the HTS221 (0x5F) and the board's other sensors */
#define I2C2_SCL_PIN     GPIO_PIN_10
#define I2C2_SDA_PIN     GPIO_PIN_11

#define LED2_PORT        GPIOB     /* green, on while a packet is sent */
#define LED2_PIN         GPIO_PIN_14

#ifdef __cplusplus
extern "C" {
#endif
void Error_Handler(void);
#ifdef __cplusplus
}
#endif

#endif /* MAIN_H_ */
