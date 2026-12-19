/*
 * vl53l7cx_buffers.c
 *
 * ST's VL53L7CX firmware, default configuration, default crosstalk and NVM
 * command (third_party/st/vl53l7cx_buffers.h, unchanged, BSD-3-Clause),
 * compiled once, as C so the arrays are visible to the driver (C++ would
 * give a const array internal linkage). Declared for the driver in
 * inc/Vl53l7cxBuffers.h. About 88 KB of flash.
 */
#include "../third_party/st/vl53l7cx_buffers.h"	/* finds its stand-in vl53l7cx_platform.h beside it */

const uint32_t vl53l7cx_firmware_size = (uint32_t)sizeof(VL53L7CX_FIRMWARE);
const uint32_t vl53l7cx_default_configuration_size = (uint32_t)sizeof(VL53L7CX_DEFAULT_CONFIGURATION);
const uint32_t vl53l7cx_default_xtalk_size = (uint32_t)sizeof(VL53L7CX_DEFAULT_XTALK);
const uint32_t vl53l7cx_get_nvm_cmd_size = (uint32_t)sizeof(VL53L7CX_GET_NVM_CMD);
