/*
 * vl53l8cx_buffers.c
 *
 * ST's VL53L8CX firmware, default configuration, default crosstalk and NVM
 * command (third_party/st/vl53l8cx_buffers.h, unchanged, BSD-3-Clause),
 * compiled once, as C so the arrays are visible to the driver (C++ would
 * give a const array internal linkage). Declared for the driver in
 * inc/Vl53l8cxBuffers.h. About 88 KB of flash.
 */
#include "../third_party/st/vl53l8cx_buffers.h"	/* finds its stand-in vl53l8cx_platform.h beside it */

const uint32_t vl53l8cx_firmware_size = (uint32_t)sizeof(VL53L8CX_FIRMWARE);
const uint32_t vl53l8cx_default_configuration_size = (uint32_t)sizeof(VL53L8CX_DEFAULT_CONFIGURATION);
const uint32_t vl53l8cx_default_xtalk_size = (uint32_t)sizeof(VL53L8CX_DEFAULT_XTALK);
const uint32_t vl53l8cx_get_nvm_cmd_size = (uint32_t)sizeof(VL53L8CX_GET_NVM_CMD);
