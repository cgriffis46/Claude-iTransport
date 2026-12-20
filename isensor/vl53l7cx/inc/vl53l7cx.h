/*
 * vl53l7cx.h
 *
 *  ST VL53L7CX multizone time-of-flight sensor (4x4 or 8x8 zones, 60 x 60
 *  degrees, up to four targets a zone), non-blocking state machine, on I2C
 *  (the only bus the chip has: datasheet DS13865 Rev 8, 7-bit address 0x29,
 *  up to 1 MHz, 16-bit register index MSB first).
 *
 *  vl53l7cx<TTransport, N> is vl53lmz (isensor/vl53l8cx/inc/vl53lmz.h, the
 *  engine it shares with vl53l8cx) with the VL53L7CX's traits below. It
 *  inherits from TTransport, which must be an I2cBlockTransport
 *  (itransport/inc/I2cBlockTransport.h: the 16-bit index as the header,
 *  writes as one transfer, a read as the index, STOP, then the data, as
 *  the datasheet's figures 13 and 15 show):
 *
 *      vl53l7cx<Stm32HalI2cBlockTransport, 1> tof(param, &hi2c1, 0x29, i2c1Mutex);
 *
 *  N, the targets reported per zone (1..4), is ST's
 *  VL53L7CX_NB_TARGET_PER_ZONE, fixed at compile time as ST's is.
 *
 *  Everything vl53l8cx.h says about main(), sleep(), onInt(), reconfigure(),
 *  the parameters and the results holds here. What differs, as ST's ULD
 *  "VL53L7CX_1.2.3" (stm32duino's VL53L7CX library 1.0.3, BSD-3) does it:
 *   - The ID: 0xF0, revision 0x02 (the datasheet agrees: section 5.2;
 *     the VL53L5CX answers the same, so it is taken for one too).
 *   - Firmware access: page 2 0x03 = 0x0D, then page 1 0x21 bit 4 polled
 *     (the L8CX writes page 1 0x06 and waits for 0x21 = 4); the same
 *     before the MCU reset in place of the L8CX's 0x06 = 3.
 *   - Waking the MCU: also 0x0C = 0 and page 1 0x20 = 7, then 6.
 *   - The MCU boot: status 0 bit 7 then status 1 must read 0 (anything
 *     else is ST's error, kept in lastError()), or status 0 bit 0. ST's
 *     code carries on silently when 500 ms pass without either; this
 *     driver fails and starts again.
 *   - No firmware checksum read and no laser safety flag checked (ST's
 *     L7CX code has neither).
 *   - Five DCI indices (single range, output config, enables, list, pipe
 *     control) and, for one target, the result blocks sit lower.
 *   - A negative distance is reported as 0, as ST's L7CX get_ranging_data()
 *     does.
 *  The firmware (86016 bytes, "MM1.4"), the default configuration,
 *  crosstalk and NVM command are ST's (third_party/st), compiled once as C
 *  (vl53l7cx_buffers, about 88 KB of flash).
 *
 *  The I2C transfers are big (4096 bytes of firmware a write, 86 KB in all:
 *  about 1 s at 1 MHz, 2.3 s at 400 kHz), so the bus timeout is 1 s.
 *
 *  Not done: as vl53l8cx (crosstalk calibration, thresholds, the motion
 *  indicator, power modes, changing the I2C address, the I2C_RST pin), and
 *  the VL53L5CX. Not run against a chip.
 */

#ifndef VL53L7CX_H_
#define VL53L7CX_H_

#include "vl53lmz.h"
#include "Vl53l7cxBuffers.h"

namespace VL53 {

// ---- vl53l7cx_is_alive() and vl53l7cx_init(), up to the NVM command: ST's ULD 1.2.3 ----

static const vl53l8cx_op_t vl53lmz_l7cx_init[] = {
	// is_alive()
	VLMZ_W(0x7FFF, 0x00), VLMZ_RD(0x0000, 2), VLMZ_HOOK(vl53l8cx_h_device_id), VLMZ_W(0x7FFF, 0x02),
	// SW reboot sequence
	VLMZ_W(0x7FFF, 0x00), VLMZ_W(0x0009, 0x04), VLMZ_W(0x000F, 0x40), VLMZ_W(0x000A, 0x03),
	VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x01),
	VLMZ_W(0x0101, 0x00), VLMZ_W(0x0102, 0x00), VLMZ_W(0x010A, 0x01), VLMZ_W(0x4002, 0x01),
	VLMZ_W(0x4002, 0x00), VLMZ_W(0x010A, 0x03), VLMZ_W(0x0103, 0x01), VLMZ_W(0x000C, 0x00),
	VLMZ_W(0x000F, 0x43), VLMZ_WAIT(1), VLMZ_W(0x000F, 0x40), VLMZ_W(0x000A, 0x01), VLMZ_WAIT(100),
	// Wait for the sensor to boot
	VLMZ_W(0x7FFF, 0x00), VLMZ_POLL(0x0006, 1, 0, 0xFF, 1),
	VLMZ_W(0x000E, 0x01), VLMZ_W(0x7FFF, 0x02),
	// Enable FW access
	VLMZ_W(0x0003, 0x0D), VLMZ_W(0x7FFF, 0x01), VLMZ_POLL(0x0021, 1, 0, 0x10, 0x10),
	VLMZ_W(0x7FFF, 0x00),
	// Enable host access to GO1
	VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x01),
	// Power ON status
	VLMZ_W(0x7FFF, 0x00), VLMZ_W(0x0101, 0x00), VLMZ_W(0x0102, 0x00), VLMZ_W(0x010A, 0x01),
	VLMZ_W(0x4002, 0x01), VLMZ_W(0x4002, 0x00), VLMZ_W(0x010A, 0x03), VLMZ_W(0x0103, 0x01),
	VLMZ_W(0x400F, 0x00), VLMZ_W(0x021A, 0x43), VLMZ_W(0x021A, 0x03), VLMZ_W(0x021A, 0x01),
	VLMZ_W(0x021A, 0x00), VLMZ_W(0x0219, 0x00), VLMZ_W(0x021B, 0x00),
	// Wake up MCU
	VLMZ_W(0x7FFF, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x00), VLMZ_W(0x7FFF, 0x01),
	VLMZ_W(0x0020, 0x07), VLMZ_W(0x0020, 0x06),
	// Download FW into the VL53L7CX
	VLMZ_W(0x7FFF, 0x09), VLMZ_WB(0x0000, vl53l8cx_src_fw0, 0x8000),
	VLMZ_W(0x7FFF, 0x0A), VLMZ_WB(0x0000, vl53l8cx_src_fw1, 0x8000),
	VLMZ_W(0x7FFF, 0x0B), VLMZ_WB(0x0000, vl53l8cx_src_fw2, 0x5000),
	VLMZ_W(0x7FFF, 0x01),
	// Check if FW correctly downloaded
	VLMZ_W(0x7FFF, 0x02), VLMZ_W(0x0003, 0x0D), VLMZ_W(0x7FFF, 0x01),
	VLMZ_POLL(0x0021, 1, 0, 0x10, 0x10),
	VLMZ_W(0x7FFF, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x01),
	// Reset MCU and wait boot
	VLMZ_W(0x7FFF, 0x00), VLMZ_W(0x0114, 0x00), VLMZ_W(0x0115, 0x00), VLMZ_W(0x0116, 0x42),
	VLMZ_W(0x0117, 0x00), VLMZ_W(0x000B, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x00),
	VLMZ_W(0x000B, 0x01),
	VLMZ_BOOT(),
	VLMZ_W(0x7FFF, 0x02),
	VLMZ_HOOK(vl53l8cx_h_init_tail)
};

// The VL53L7CX's traits (vl53lmz.h): ST's vl53l7cx_api.h.
struct vl53lmz_l7cx {
	static constexpr uint8_t revision = 0x02;
	static const vl53l8cx_op_t* initScript() { return vl53lmz_l7cx_init; }
	static const uint8_t* firmware() { return VL53L7CX_FIRMWARE; }
	static const uint8_t* config() { return VL53L7CX_DEFAULT_CONFIGURATION; }
	static const uint8_t* xtalk() { return VL53L7CX_DEFAULT_XTALK; }
	static const uint8_t* nvmCmd() { return VL53L7CX_GET_NVM_CMD; }
	static const uint32_t* bhOne() {
		static const uint32_t bh[12] = {0x0000000Du, 0x54B400C0u, 0x54C00040u, 0x54D00104u, 0x55D00404u,
			0xCF7C0401u, 0xCFBC0404u, 0xD2BC0402u, 0xD33C0402u, 0xD43C0401u, 0xD47C0401u, 0xCC5008C0u};
		return bh;
	}
	static constexpr uint16_t dciSingleRange = 0xCD5C;
	static constexpr uint16_t dciOutputConfig = 0xCD60;
	static constexpr uint16_t dciOutputEnables = 0xCD68;
	static constexpr uint16_t dciOutputList = 0xCD78;
	static constexpr uint16_t dciPipeControl = 0xCF78;
	static constexpr bool checkLaser = false;
	static constexpr bool clampDistance = true;
	static constexpr bool bootNeedsStatus1Zero = true;
	static constexpr bool spi = false;
};

template <typename TTransport, uint8_t N = 1>
using vl53l7cx = vl53lmz<TTransport, vl53lmz_l7cx, N>;

typedef vl53l8cx_param_t vl53l7cx_param_t;
typedef vl53l8cx_state_t vl53l7cx_state_t;
template <uint8_t N = 1> using vl53l7cx_results_t = vl53l8cx_results_t<N>;

} /* namespace VL53 */

#endif /* VL53L7CX_H_ */
