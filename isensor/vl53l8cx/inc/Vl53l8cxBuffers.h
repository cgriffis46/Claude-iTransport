/*
 * Vl53l8cxBuffers.h
 *
 * ST's VL53L8CX buffers (third_party/st/vl53l8cx_buffers.h), compiled once
 * in src/vl53l8cx_buffers.c: link that file (CMake's vl53l8cx_sensor does).
 */
#ifndef VL53L8CX_BUFFERS_DECL_H_
#define VL53L8CX_BUFFERS_DECL_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const uint8_t VL53L8CX_FIRMWARE[];					// 86016 bytes, 0x15000
extern const uint8_t VL53L8CX_DEFAULT_CONFIGURATION[];		// 972
extern const uint8_t VL53L8CX_DEFAULT_XTALK[];				// 776
extern const uint8_t VL53L8CX_GET_NVM_CMD[];				// 40
extern const uint32_t vl53l8cx_firmware_size;
extern const uint32_t vl53l8cx_default_configuration_size;
extern const uint32_t vl53l8cx_default_xtalk_size;
extern const uint32_t vl53l8cx_get_nvm_cmd_size;

#ifdef __cplusplus
}
#endif

#endif
