/*
 * main.h — pins and handles of the bring-up firmware. The transports
 * include "main.h" for the HAL, as in a CubeMX project.
 *
 * NUCLEO-L432KC (Arduino Nano pin names in brackets):
 *
 *   W5500 module          ATWINC1500 module      ESP-AT module (ESP-01, ESP32 DevKit, ...)
 *   SCK   PA5  [A4]       SCK      PA5  [A4]     TX  -> PA10 [D0]  USART1_RX
 *   MISO  PA6  [A5]       MISO     PA6  [A5]     RX  <- PA9  [D1]  USART1_TX
 *   MOSI  PA7  [A6]       MOSI     PA7  [A6]     EN     PA8  [D9]
 *   CS    PA4  [A3]       CS       PA4  [A3]
 *   INT   PA1  [A1]       IRQN     PA1  [A1]     Log: USART2 on the ST-LINK virtual COM port
 *   RSTn  PA3  [A2]       RESET_N  PA3  [A2]          (PA2 TX, PA15 RX), 115200 8N1
 *                         CHIP_EN, WAKE: 3.3 V   LED: LD3, PB3 [D13]
 *
 *   One of the three per build (an L432 board has one network interface).
 *
 *   The display and sensor (BRINGUP_HMI; not with ESP-AT, which has these pins):
 *   I2C1 SCL PA9 [D1], SDA PA10 [D0]: SSD1306 OLED 0x3C, LPS35HW 0x5D.
 *   (Not PB6/PB7 [D5/D4]: SB16/SB18 join them to SPI1's PA5/PA6.)
 */
#ifndef MAIN_H
#define MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32l4xx_hal.h"

#define W5500_CS_Pin        GPIO_PIN_4
#define W5500_CS_GPIO_Port  GPIOA
#define W5500_INT_Pin       GPIO_PIN_1
#define W5500_INT_GPIO_Port GPIOA
#define W5500_RST_Pin       GPIO_PIN_3
#define W5500_RST_GPIO_Port GPIOA
#define ESP_EN_Pin          GPIO_PIN_8
#define ESP_EN_GPIO_Port    GPIOA
#define LED_Pin             GPIO_PIN_3
#define LED_GPIO_Port       GPIOB

extern SPI_HandleTypeDef  hspi1;
extern I2C_HandleTypeDef  hi2c1;    /* display and sensor */
extern UART_HandleTypeDef huart1;   /* ESP-AT module */
extern UART_HandleTypeDef huart2;   /* log */

void Error_Handler(void);

#ifdef __cplusplus
}
#endif

#endif /* MAIN_H */
