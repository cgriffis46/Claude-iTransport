/*
 * Stand-in for ST's stm32l4xx.h, so that ST's SPIRIT1 library
 * (STM32CubeL4's B-L475E-IOT01A SubGhz example: spsgrf.c, spsgrf_io.h)
 * compiles on a PC for spirit1_ref_test. Only the types spsgrf_io.h's
 * prototypes name; its pin macros are never expanded.
 */
#ifndef SPIRIT1_REF_STM32L4XX_H
#define SPIRIT1_REF_STM32L4XX_H
#include <stdint.h>
typedef enum { RESET = 0, SET = 1 } FlagStatus;
typedef enum { DISABLE = 0, ENABLE = 1 } FunctionalState;
typedef enum { GPIO_PIN_RESET = 0, GPIO_PIN_SET = 1 } GPIO_PinState;
#endif
