/*
 * main.h — pins and handles of the B-L475E-IOT01A Wi-Fi bring-up. The
 * transports include "main.h" for the HAL, as in a CubeMX project.
 *
 * Pins from ST's es_wifi_io.c and BSP (STM32CubeL4, B-L475E-IOT01A), and
 * Zephyr's disco_l475_iot1 devicetree; not checked against the board's
 * schematic:
 *
 *   ISM43362 Wi-Fi (SPI3, AF6)          also on SPI3, held quiet here
 *     SCK   PC10   MISO PC11 (pull-up)    SPSGRF (SPIRIT1)  CS PB5 high, SDN PB15 high (shut down)
 *     MOSI  PC12                          SPBTLE-RF         CS PD13 high, RESET PA8 low (held in reset)
 *     CS    PE0    (low to talk)
 *     RSTN  PE8    (low: reset)         Log: USART1 PB6 TX / PB7 RX, the ST-LINK
 *     WAKEUP PB13                            virtual COM port, 115200 8N1
 *     READY PE1    (CMD/DATA READY,     LED2: PB14
 *                   EXTI1 rising)
 *
 *   MX25R6435F QSPI flash (QUADSPI, AF10; ST's BSP stm32l475e_iot01_qspi.c)
 *     CLK PE10, NCS PE11, IO0..IO3 PE12..PE15
 *
 *   I2C2 (AF4; ST's BSP stm32l475e_iot01.c): SCL PB10, SDA PB11
 *     HTS221 0x5F (humidity, temperature), LPS22HB 0x5D (pressure)
 */
#ifndef MAIN_H
#define MAIN_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32l4xx_hal.h"

#define WIFI_CS_Pin          GPIO_PIN_0
#define WIFI_CS_GPIO_Port    GPIOE
#define WIFI_RST_Pin         GPIO_PIN_8
#define WIFI_RST_GPIO_Port   GPIOE
#define WIFI_WAKE_Pin        GPIO_PIN_13
#define WIFI_WAKE_GPIO_Port  GPIOB
#define WIFI_READY_Pin       GPIO_PIN_1
#define WIFI_READY_GPIO_Port GPIOE
#define SPIRIT_CS_Pin        GPIO_PIN_5
#define SPIRIT_CS_GPIO_Port  GPIOB
#define SPIRIT_SDN_Pin       GPIO_PIN_15
#define SPIRIT_SDN_GPIO_Port GPIOB
#define BLE_CS_Pin           GPIO_PIN_13
#define BLE_CS_GPIO_Port     GPIOD
#define BLE_RST_Pin          GPIO_PIN_8
#define BLE_RST_GPIO_Port    GPIOA
#define LED_Pin              GPIO_PIN_14
#define LED_GPIO_Port        GPIOB
#define FRAM_CS_Pin          GPIO_PIN_2     /* Arduino D10, with -DPLC_RETAIN_STORE=FRAM */
#define FRAM_CS_GPIO_Port    GPIOA

extern SPI_HandleTypeDef  hspi3;    /* ISM43362, 16-bit words */
extern SPI_HandleTypeDef  hspi1;    /* the Arduino header's SPI: an FRAM (PLC_RETAIN_STORE=FRAM) */
extern UART_HandleTypeDef huart1;   /* log */
extern RNG_HandleTypeDef  hrng;     /* TLS entropy (the AWS build) */
extern QSPI_HandleTypeDef hqspi;    /* MX25R6435F */
extern I2C_HandleTypeDef  hi2c2;    /* HTS221, LPS22HB (the board's sensors) */
extern RTC_HandleTypeDef  hrtc;

void Error_Handler(void);

#ifdef __cplusplus
}
#endif

#endif /* MAIN_H */
