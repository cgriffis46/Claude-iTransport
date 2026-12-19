/*
 * vl53l8cx.h
 *
 *  ST VL53L8CX multizone time-of-flight sensor (4x4 or 8x8 zones, up to
 *  four targets a zone), non-blocking state machine, on SPI.
 *
 *  The bus is chosen by the template argument. vl53l8cx<TTransport, N>
 *  inherits from TTransport, which must be an iBlockTransport
 *  (itransport/inc/iBlockTransport.h): a 2-byte address as the header, the
 *  data after it, under one chip-select (SPI mode 3, MSB first), or an
 *  I2cBlockTransport (I2C at 0x29, the 16-bit index as the header):
 *
 *      vl53l8cx<Stm32HalSpiBlockTransport, 2> tof(param, &hspi1, TOF_CS_GPIO_Port, TOF_CS_Pin, spi1Mutex);
 *      vl53l8cx<Stm32HalI2cBlockTransport, 1> tof(param, &hi2c1, 0x29, i2c1Mutex);
 *
 *  vl53l8cx is vl53lmz (vl53lmz.h, the engine it shares with vl53l7cx)
 *  with the VL53L8CX's traits below.
 *
 *  N, the targets reported per zone (1..4), is ST's
 *  VL53L8CX_NB_TARGET_PER_ZONE, fixed at compile time as ST's is: more
 *  targets cost RAM (results()) and SPI time, and show a second surface
 *  behind the first (a reflection off shiny steel, say).
 *
 *  Call main(now) every pass of the loop. It never waits on the bus. When a
 *  state has nothing to do it calls sleep(), an empty stub here;
 *  xvl53l8cx.h sleeps the thread, and onInt() (INT's interrupt) wakes it.
 *
 *  What it does, as ST's ultra lite driver (ULD) 1.3.0 does it (stm32duino's
 *  VL53L8CX library 2.1.0, BSD-3), step for step:
 *   - Optionally LPn low for 10 ms, then high (param.pins), as ST's
 *     Arduino begin() does.
 *   - The ID (page 0 0x00/0x01: 0xF0, 0x0C), as ST's is_alive(): another
 *     chip fails (wrongChip()) and is tried again after the back-off.
 *   - vl53l8cx_init(): ST's reboot sequence, the boot polled (0x06), the
 *     firmware (86016 bytes, third_party/st) written to pages 9, 10 and 11
 *     in 4096 byte transfers (ST's chunk), the MCU reset and its boot
 *     polled, the firmware's checksum read back (0x0C0B6C9E, else a
 *     fault), the NVM's offset data read, ST's offset and default
 *     crosstalk sent for 4x4, ST's default configuration (972 bytes, the
 *     one byte that depends on the targets per zone set for N), the pipe
 *     control and target count, single range.
 *   - The parameters, as ST's set_resolution() (DSS and zone
 *     configuration, then the offset and crosstalk for that resolution,
 *     4x4 averaged from 8x8 as ST does), set_ranging_frequency_hz(),
 *     set_ranging_mode(), set_integration_time_ms() (autonomous only),
 *     set_sharpener_percent() and set_target_order() write them, then
 *     start_ranging(): every output but the motion indicator, the output
 *     list, sizes and enables, interrupt mode (0x09 = 5), the start
 *     command; the firmware's data size and the laser safety flag checked.
 *   - Ranging: a frame polled (the first four bytes: a new stream count,
 *     0x05, status bits) from three quarters of a period after the last
 *     (or at once on onInt()), then read whole and parsed as ST's
 *     get_ranging_data() does (block headers, the same scaling, status 255
 *     where no target); a frame whose header and footer IDs differ is
 *     counted and dropped. A GO2 error in the status bytes, or no frame
 *     in two periods + 500 ms, fails, and the driver starts again (LPn
 *     cycled if it has the pin).
 *   - reconfigure(): ST's stop_ranging() (the MCU stop, unless the
 *     firmware already stopped), the parameters again, a new start.
 *   Every poll has ST's timeout (2 s; 5 s for the stop), never a busy
 *   wait. ST's 10 ms pause after each poll is only taken while the answer
 *   isn't there yet.
 *
 *  Each command to the firmware ends at 0x2FFF (the firmware acts on
 *  that byte, judging by ST's code: every one ends there): this driver
 *  sends each in one transfer, as ST does.
 *
 *  Not done: the crosstalk calibration (ST's plugin: a calibration target
 *  behind the cover glass), detection thresholds and the motion indicator
 *  (ST's plugins), power modes (sleep/deep sleep), changing the I2C
 *  address, external sync. Not run against a chip; ST's datasheet not
 *  read (ST's code is the reference).
 */


#ifndef VL53L8CX_H_
#define VL53L8CX_H_

#include "vl53lmz.h"
#include "Vl53l8cxBuffers.h"

namespace VL53 {

// ---- vl53l8cx_init(), up to the NVM command: ST's ULD 1.3.0 ----

static const vl53l8cx_op_t vl53lmz_l8cx_init[] = {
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
	VLMZ_W(0x7FFF, 0x01), VLMZ_W(0x0006, 0x01), VLMZ_POLL(0x0021, 1, 0, 0xFF, 0x04),
	VLMZ_W(0x7FFF, 0x00),
	// Enable host access to GO1
	VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x01),
	// Power ON status
	VLMZ_W(0x7FFF, 0x00), VLMZ_W(0x0101, 0x00), VLMZ_W(0x0102, 0x00), VLMZ_W(0x010A, 0x01),
	VLMZ_W(0x4002, 0x01), VLMZ_W(0x4002, 0x00), VLMZ_W(0x010A, 0x03), VLMZ_W(0x0103, 0x01),
	VLMZ_W(0x400F, 0x00), VLMZ_W(0x021A, 0x43), VLMZ_W(0x021A, 0x03), VLMZ_W(0x021A, 0x01),
	VLMZ_W(0x021A, 0x00), VLMZ_W(0x0219, 0x00), VLMZ_W(0x021B, 0x00),
	// Wake up MCU
	VLMZ_W(0x7FFF, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x7FFF, 0x01),
	// Download FW into the VL53L8CX
	VLMZ_W(0x7FFF, 0x09), VLMZ_WB(0x0000, vl53l8cx_src_fw0, 0x8000),
	VLMZ_W(0x7FFF, 0x0A), VLMZ_WB(0x0000, vl53l8cx_src_fw1, 0x8000),
	VLMZ_W(0x7FFF, 0x0B), VLMZ_WB(0x0000, vl53l8cx_src_fw2, 0x5000),
	VLMZ_W(0x7FFF, 0x01),
	// Check if FW correctly downloaded
	VLMZ_W(0x7FFF, 0x01), VLMZ_W(0x0006, 0x03), VLMZ_WAIT(5),
	VLMZ_W(0x7FFF, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x01),
	// Reset MCU and wait boot
	VLMZ_W(0x7FFF, 0x00), VLMZ_W(0x0114, 0x00), VLMZ_W(0x0115, 0x00), VLMZ_W(0x0116, 0x42),
	VLMZ_W(0x0117, 0x00), VLMZ_W(0x000B, 0x00), VLMZ_RD(0x7FFF, 1), VLMZ_W(0x000C, 0x00),
	VLMZ_W(0x000B, 0x01),
	VLMZ_BOOT(),
	VLMZ_W(0x7FFF, 0x02),
	// Firmware checksum (0x812FFC & 0xFFFF)
	VLMZ_RD(0x2FFC, 4), VLMZ_HOOK(vl53l8cx_h_checksum),
	VLMZ_HOOK(vl53l8cx_h_init_tail)
};

// The VL53L8CX's traits (vl53lmz.h): ST's vl53l8cx_api.h.
struct vl53lmz_l8cx {
	static constexpr uint8_t revision = 0x0C;
	static const vl53l8cx_op_t* initScript() { return vl53lmz_l8cx_init; }
	static const uint8_t* firmware() { return VL53L8CX_FIRMWARE; }
	static const uint8_t* config() { return VL53L8CX_DEFAULT_CONFIGURATION; }
	static const uint8_t* xtalk() { return VL53L8CX_DEFAULT_XTALK; }
	static const uint8_t* nvmCmd() { return VL53L8CX_GET_NVM_CMD; }
	static const uint32_t* bhOne() {
		static const uint32_t bh[12] = {0x0000000Du, 0x54B400C0u, 0x54C00040u, 0x54D00104u, 0x55D00404u,
			0xDB840401u, 0xDBC40404u, 0xDEC40402u, 0xDF440402u, 0xE0440401u, 0xE0840401u, 0xD85808C0u};
		return bh;
	}
	static constexpr uint16_t dciSingleRange = 0xD964;
	static constexpr uint16_t dciOutputConfig = 0xD968;
	static constexpr uint16_t dciOutputEnables = 0xD970;
	static constexpr uint16_t dciOutputList = 0xD980;
	static constexpr uint16_t dciPipeControl = 0xDB80;
	static constexpr bool checkLaser = true;
	static constexpr bool clampDistance = false;
	static constexpr bool bootNeedsStatus1Zero = false;
	static constexpr bool spi = true;
};

template <typename TTransport, uint8_t N = 1>
using vl53l8cx = vl53lmz<TTransport, vl53lmz_l8cx, N>;

} /* namespace VL53 */

#endif /* VL53L8CX_H_ */
