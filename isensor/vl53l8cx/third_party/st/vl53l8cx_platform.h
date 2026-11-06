/*
 * vl53l8cx_platform.h
 *
 * Stands in for ST's platform header so that ST's vl53l8cx_buffers.h
 * (third_party/st) compiles: it only needs uint8_t and the number of
 * targets per zone. Compiled with one target; the driver changes the one
 * configuration byte that depends on it (see vl53l8cx_buffers.c).
 */
#ifndef VL53L8CX_PLATFORM_STANDIN_H_
#define VL53L8CX_PLATFORM_STANDIN_H_
#include <stdint.h>
#define VL53L8CX_NB_TARGET_PER_ZONE 1U
#endif
