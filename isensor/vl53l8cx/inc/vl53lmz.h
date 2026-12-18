/*
 * vl53lmz.h
 *
 *  The engine behind vl53l8cx (vl53l8cx.h) and vl53l7cx (isensor/vl53l7cx):
 *  ST's multizone time-of-flight sensors (4x4 or 8x8 zones, up to four
 *  targets a zone), which ST drives the same way, firmware and all, with a
 *  few differences in the start-up, the DCI's indices and the frame's
 *  block indices. Those are the chip's traits (TChip): vl53lmz_l8cx in
 *  vl53l8cx.h, vl53lmz_l7cx in vl53l7cx.h. Include one of those, not this.
 *  ("VL53LMZ": the name ST is believed to give its common L5CX/L7CX/L8CX
 *  driver; general knowledge, not checked here.)
 *
 *  The bus is the template argument TTransport, an iBlockTransport
 *  (itransport/inc/iBlockTransport.h): a 2-byte address as the header,
 *  then the data.
 *   - On SPI (the VL53L8CX only; SpiBlockTransport and the like) bit 15 of
 *     the address is set to write, as ST's SPI platform does (mode 3).
 *   - On I2C (an I2cBlockTransport: the VL53L7CX, or the VL53L8CX on I2C)
 *     the address is the plain 16-bit index, as the datasheet draws it
 *     (DS13865 figures 12 to 15). A 4 KB firmware piece takes about 0.4 s
 *     at 100 kHz, so the bus timeout is 1 s there, 200 ms on SPI.
 *
 *  See vl53l8cx.h for what the driver does, which is the same for both.
 */

#ifndef VL53LMZ_H_
#define VL53LMZ_H_

#include <stdint.h>
#include <string.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "iBlockTransport.h"
#include "SensorStateMachine.h"
#include "Rangefinder.h"
#include "I2cBlockTransport.h"

namespace VL53 {

// The board's pins, all optional (injected in vl53l8cx_param_t::pins).
class iVl53l8cxPins {
public:
	virtual ~iVl53l8cxPins() {}
	// LPn: low powers the sensor down (its configuration and firmware are
	// lost), high runs it. Called at every (re)start: low 10 ms, then high.
	virtual void lpn(bool high) = 0;
};

typedef enum vl53l8cx_mode_t{
	vl53l8cx_continuous = 1,	// back to back at the ranging frequency
	vl53l8cx_autonomous = 3		// integration_ms of light per frame, idle between
}vl53l8cx_mode_t;

typedef enum vl53l8cx_order_t{
	vl53l8cx_order_keep = 0,	// the firmware's default (ST's: strongest)
	vl53l8cx_order_closest = 1,
	vl53l8cx_order_strongest = 2
}vl53l8cx_order_t;

typedef struct vl53l8cx_param_t{
	iVl53l8cxPins *pins;		// nullptr: no LPn control
	uint8_t resolution;			// 16 (4x4) or 64 (8x8); anything else is 16
	// Frames a second. ST's documentation (general knowledge, not checked)
	// gives 1..60 for 4x4 and 1..15 for 8x8: held to those.
	uint8_t frequency_hz;
	vl53l8cx_mode_t mode;
	uint16_t integration_ms;	// autonomous only, 2..1000; 0 keeps ST's default
	// 0..99 % (how much a zone's signal is kept out of its neighbours);
	// 0xFF keeps the firmware's default.
	uint8_t sharpener_percent;
	vl53l8cx_order_t target_order;
	// INT is wired to an interrupt that calls onInt(): the poll then waits
	// for it (a backstop poll a period and a half on). false: polled from
	// three quarters of a period.
	bool use_interrupt;
	uint16_t poll_ms;			// between polls once due; 0 means 2
}vl53l8cx_param_t;

// One frame, as ST's VL53L8CX_ResultsData after its conversions. Zone z's
// target t is at [z * N + t]. Only the first zones() zones are filled.
template <uint8_t N>
struct vl53l8cx_results_t {
	int8_t silicon_temp_c;
	uint8_t zones;						// 16 or 64; 0 before the first frame
	uint8_t stream_count;
	uint32_t at_ms;
	uint32_t ambient_per_spad[64];		// kcps/SPAD
	uint8_t nb_target_detected[64];
	uint32_t nb_spads_enabled[64];
	uint32_t signal_per_spad[64 * N];	// kcps/SPAD
	uint16_t range_sigma_mm[64 * N];
	int16_t distance_mm[64 * N];
	uint8_t reflectance[64 * N];		// estimated, %
	uint8_t target_status[64 * N];		// 5 and 9 valid (ST's comment); 255 no target
};

// ST's comment in its ULD: "5 & 9 means ranging OK".
inline bool vl53l8cx_status_valid(uint8_t status) { return status == 5 || status == 9; }

// The size of a frame the firmware sends, for a resolution and N targets,
// with every output but the motion indicator: start_ranging()'s sum.
constexpr uint32_t vl53l8cx_frame_bytes(uint32_t zones, uint32_t n) {
	return 4 + (12 + 4) + (4 + 4)			// start, metadata, common data
		+ (zones * 4 + 4) + (zones * 4 + 4)	// ambient, SPADs (per zone)
		+ (zones + 4)						// targets detected (per zone)
		+ (zones * n * 4 + 4) + (zones * n * 2 + 4) + (zones * n * 2 + 4)	// signal, sigma, distance
		+ (zones * n + 4) + (zones * n + 4)	// reflectance, status
		+ 24;
}

// The script: start-up and set-up as steps, each one bus access (a DCI
// command three), run by the states below. Public for the tables.
typedef enum vl53l8cx_kind_t : uint8_t {
	vl53l8cx_k_w8,		// addr = a
	vl53l8cx_k_rd,		// len bytes from addr into the small buffer (len <= 4), or the big one
	vl53l8cx_k_wblk,	// len bytes from source a (vl53l8cx_src_t) to addr, in 4096 byte transfers
	vl53l8cx_k_poll,	// read len bytes at addr until (byte a & b) == c: ST's poll_for_answer
	vl53l8cx_k_poll_long,	// the same with stop_ranging()'s 5 s
	vl53l8cx_k_poll_boot,	// ST's poll_for_mcu_boot
	vl53l8cx_k_wait,	// len ms
	vl53l8cx_k_dci_rd,	// ST's dci_read_data(addr = index, len = size) into the DCI buffer
	vl53l8cx_k_dci_wr,	// ST's dci_write_data from the DCI buffer
	vl53l8cx_k_setb,	// DCI buffer[a] = b
	vl53l8cx_k_hook		// hook(a)
}vl53l8cx_kind_t;

typedef enum vl53l8cx_src_t : uint8_t {
	vl53l8cx_src_fw0, vl53l8cx_src_fw1, vl53l8cx_src_fw2,	// the firmware's three pages
	vl53l8cx_src_nvm_cmd,		// ST's GET_NVM_CMD
	vl53l8cx_src_buf,			// the big buffer (offset, crosstalk, configuration)
	vl53l8cx_src_start_cmd		// {0, 3, 0, 0}
}vl53l8cx_src_t;

typedef struct vl53l8cx_op_t{ uint8_t kind, a, b, c; uint16_t addr, len; }vl53l8cx_op_t;

// For the traits' init scripts
#define VLMZ_W(r, v)            {VL53::vl53l8cx_k_w8, (uint8_t)(v), 0, 0, (uint16_t)(r), 0}
#define VLMZ_RD(r, n)           {VL53::vl53l8cx_k_rd, 0, 0, 0, (uint16_t)(r), (uint16_t)(n)}
#define VLMZ_WB(r, s, n)        {VL53::vl53l8cx_k_wblk, (uint8_t)(s), 0, 0, (uint16_t)(r), (uint16_t)(n)}
#define VLMZ_POLL(r, n, p, m, e) {VL53::vl53l8cx_k_poll, (uint8_t)(p), (uint8_t)(m), (uint8_t)(e), (uint16_t)(r), (uint16_t)(n)}
#define VLMZ_WAIT(ms)           {VL53::vl53l8cx_k_wait, 0, 0, 0, 0, (uint16_t)(ms)}
#define VLMZ_HOOK(h)            {VL53::vl53l8cx_k_hook, (uint8_t)(h), 0, 0, 0, 0}
#define VLMZ_BOOT()             {VL53::vl53l8cx_k_poll_boot, 0, 0, 0, 0, 0}

typedef enum vl53l8cx_hook_t : uint8_t {
	vl53l8cx_h_checksum,		// the firmware's checksum (VL53L8CX)
	vl53l8cx_h_device_id,		// page 0 0x00/0x01 against the chip's
	vl53l8cx_h_init_tail,		// build the rest of init (NVM, offset, crosstalk, configuration)
	vl53l8cx_h_nvm,				// keep the offset data read from NVM
	vl53l8cx_h_offset,			// build the offset data for the resolution
	vl53l8cx_h_xtalk,			// build the crosstalk data for the resolution
	vl53l8cx_h_config,			// the default configuration into the buffer, for N targets
	vl53l8cx_h_pipe,			// the DCI buffer: pipe control
	vl53l8cx_h_nb_target,		// patch the firmware's target count
	vl53l8cx_h_single_one,		// the DCI buffer: single range 1
	vl53l8cx_h_single_zero,		// ... 0
	vl53l8cx_h_configure,		// build the parameters' and the start's steps
	vl53l8cx_h_int_time,		// patch the integration time
	vl53l8cx_h_resolution,		// note the resolution read from the zone configuration
	vl53l8cx_h_output_list,		// the DCI buffer: the output list (and the frame size)
	vl53l8cx_h_output_config,	// ... the frame size and block count
	vl53l8cx_h_output_enables,	// ... the enables
	vl53l8cx_h_check_size,		// the firmware's frame size against ours
	vl53l8cx_h_check_laser,		// the laser safety flag
	vl53l8cx_h_ranging,			// started
	vl53l8cx_h_stop_decide,		// the auto-stop flag: skip the MCU stop?
	vl53l8cx_h_stop_go2,		// GO2 status 0: read status 1?
	vl53l8cx_h_stop_go2_check,	// GO2 status 1 is 0x84 or 0x85
	vl53l8cx_h_stopped			// stopped: set up again
}vl53l8cx_hook_t;

typedef enum vl53l8cx_state_t{
	vl53l8cx_init_state,
	vl53l8cx_lpn_low_state,			// LPn low 10 ms
	vl53l8cx_op_state,				// the script: issue the next step
	vl53l8cx_wait_op_state,
	vl53l8cx_pause_state,			// a wait, or between polls
	vl53l8cx_ranging_state,			// between frames
	vl53l8cx_ready_state,			// the frame's first four bytes
	vl53l8cx_wait_ready_state,
	vl53l8cx_frame_state,			// the whole frame
	vl53l8cx_wait_frame_state,
	vl53l8cx_error_state			// pause, then start again from init
}vl53l8cx_state_t;

// All times in ms.
const uint32_t vl53l8cx_bus_timeout_ms = 200;		// one SPI transfer (a 4 KB firmware piece at 1 MHz takes 33)
const uint32_t vl53lmz_i2c_timeout_ms = 1000;		// one I2C transfer (4 KB at 100 kHz takes about 370)
const uint32_t vl53l8cx_lpn_low_ms = 10;			// ST's begin()
const uint32_t vl53l8cx_poll_timeout_ms = 2000;		// ST's poll_for_answer(): 200 x 10 ms
const uint32_t vl53l8cx_poll_pause_ms = 10;			// ST's pause between those polls
const uint32_t vl53l8cx_boot_timeout_ms = 500;		// ST's poll_for_mcu_boot(): 500 x 1 ms
const uint32_t vl53l8cx_stop_timeout_ms = 5000;		// ST's stop_ranging(): 500 x 10 ms
const uint32_t vl53l8cx_frame_margin_ms = 500;		// no frame in two periods + this: a fault
const uint32_t vl53l8cx_request_poll_ms = 100;		// longest sleep while reconfigure() could arrive
const uint32_t vl53l8cx_error_backoff_ms = 500;		// in vl53l8cx_error_state before starting again
const uint16_t vl53l8cx_chunk = 4096;				// ST's VL53L8CX_COMMS_CHUNK_SIZE
const uint32_t vl53l8cx_checksum = 0x0C0B6C9Eu;		// ST's init()
const uint16_t vl53l8cx_offset_size = 488;			// ST's VL53L8CX_OFFSET_BUFFER_SIZE
const uint16_t vl53l8cx_nvm_size = 492;				// VL53L8CX_NVM_DATA_SIZE
const uint16_t vl53l8cx_xtalk_size = 776;			// VL53L8CX_XTALK_BUFFER_SIZE
const uint16_t vl53l8cx_config_size = 972;			// sizeof(VL53L8CX_DEFAULT_CONFIGURATION)
const uint16_t vl53l8cx_config_nbtar_pos = 107;		// its VL53L8CX_FW_NBTAR_RANGING byte

// What a chip's traits (TChip) give, as static members:
//   revision                    page 0 0x01 (0x00 is 0xF0 on every one)
//   initScript()                is_alive() and init() up to the NVM
//                               command, ending in vl53l8cx_h_init_tail
//   firmware(), config(), xtalk(), nvmCmd()   ST's buffers
//   bhOne()                     the 12 output block headers for one target
//                               a zone (more than one: vl53lmz_bh_multi,
//                               the same on both)
//   dciSingleRange, dciOutputConfig, dciOutputEnables, dciOutputList,
//   dciPipeControl              the DCI indices that differ
//   checkLaser                  start_ranging() reads the laser safety flag
//   clampDistance               get_ranging_data() makes negative distances 0
//   bootNeedsStatus1Zero        poll_for_mcu_boot(): GO2 status 1 must read 0
//                               (else bit 0 set) once status 0 bit 7 is
//   spi                         the chip may be on SPI
template <typename TTransport, typename TChip, uint8_t N = 1>
class vl53lmz : public SensorStateMachine<TTransport, vl53l8cx_state_t>, public Rangefinder {
	static_assert(std::is_base_of<iBlockTransport, TTransport>::value,
			"vl53lmz<TTransport>: TTransport must derive from iBlockTransport");
	static_assert(N >= 1 && N <= 4, "vl53lmz<TTransport, TChip, N>: 1..4 targets per zone");
	static constexpr bool kI2c = std::is_base_of<I2cBlockTransport, TTransport>::value;
	static_assert(kI2c || TChip::spi, "this chip has no SPI: give it an I2cBlockTransport");
	typedef SensorStateMachine<TTransport, vl53l8cx_state_t> base;
protected:
	using base::enter;
	using base::fail;
	using base::elapsed;
	using base::sleepRemaining;
	using base::issued;
	using base::landed;
	using base::finished;
	using base::errorCleared;
	using base::sleep;
	using base::_state;
	using base::last_update;
public:
	typedef vl53l8cx_results_t<N> results_t;

	template <typename... TArgs>
	explicit vl53lmz(const vl53l8cx_param_t &param, TArgs&&... transportArgs);
	virtual ~vl53lmz() {}

	void main(uint32_t nowMs);

	// From INT's interrupt (falling edge, general knowledge). ISR-safe.
	void onInt() { _intPending = true; wake(); }

	// New parameters: ranging stopped (ST's stop), set up, started again.
	// Taken up by main() when ranging (or at the next start).
	void reconfigure(const vl53l8cx_param_t &param);

	bool newData();									// true once per frame
	const results_t& results() const { return _results; }	// the last frame (zones() 0 until one)
	uint8_t zones() const { return _results.zones; }

	// Rangefinder: the nearest valid target over every zone, in m; NAN
	// with none (or before a frame). Leaves newData() alone.
	float getRange() const override;

	bool ranging() const { return _state >= vl53l8cx_ranging_state && _state < vl53l8cx_error_state; }
	uint8_t resolution() const { return _resolution; }	// as the firmware has it
	uint32_t periodMs() const { return _period; }
	uint32_t frameBytes() const { return _frameSize; }
	uint32_t corruptFrames() const { return _corrupt; }	// header and footer IDs differed: dropped
	uint32_t late() const { return _late; }				// frames read half a period late or more
	uint8_t lastError() const { return _lastError; }	// GO2's error byte, if that was the fault
	const uint8_t* offsetData() const { return _offset; }	// from NVM (ST's offset_data), for tests
	// Page 0 0x00 and 0x01 as last read at start-up (ST's is_alive()):
	// 0xF00C a VL53L8CX, 0xF002 a VL53L7CX (or a VL53L5CX: the same).
	uint16_t deviceId() const { return _deviceId; }
	uint32_t wrongChip() const { return _wrongChip; }	// start-ups refused for the ID

	// The largest frame for N targets (8x8)
	static constexpr uint32_t kFrameMax = vl53l8cx_frame_bytes(64, N);

protected:
	void onFail() override;
	virtual void wake() {}
	bool workPending() const { return _intPending || _reconfigure; }

private:
	typedef vl53l8cx_op_t Op;
	static const uint8_t kMaxDyn = 96;
	static constexpr uint32_t kBuf = kFrameMax > 1024 ? kFrameMax : 1024;

	vl53l8cx_param_t _param;
	vl53l8cx_param_t _next;
	volatile bool _reconfigure;
	volatile bool _intPending;
	results_t _results;
	bool _newData;
	uint8_t _resolution;		// as read from the zone configuration
	uint8_t _streamCount;
	uint8_t _lastError;
	uint32_t _period;
	uint32_t _frameSize;		// start_ranging()'s data_read_size
	uint32_t _phaseStart;		// a poll's start, or the last frame
	uint32_t _pollAt;
	uint32_t _corrupt, _late, _wrongChip;
	uint16_t _deviceId;
	uint8_t _forRes;			// the resolution the offset/crosstalk hook builds for

	const Op *_script;
	uint8_t _step;
	uint8_t _sub;				// a DCI step's part: 0 command, 1 poll, 2 read
	uint32_t _sent;				// a block write's bytes sent
	bool _polling;
	uint32_t _pollStart;
	Op _dyn[kMaxDyn];
	uint8_t _dynCount;
	bool _dynFull;

	// The transport fills these in after main() has returned, so they
	// have to be members and not locals.
	uint8_t _hdr[2];
	uint8_t _small[4];
	uint8_t _cmd[12 + 64];		// a DCI command or answer
	uint8_t _dci[64];			// DCI data, as ST's host-order buffer
	uint8_t _buf[kBuf];			// NVM, offset, crosstalk, configuration, a frame
	uint8_t _offset[vl53l8cx_offset_size];

	bool settled(uint32_t nowMs, uint32_t ms, vl53l8cx_state_t next);
	void run(const Op *script, uint32_t nowMs);
	void nextStep(uint32_t nowMs);
	void issueStep(uint32_t nowMs);
	void landStep(uint32_t nowMs);
	void hook(uint8_t which, uint32_t nowMs);
	void dyn(uint8_t kind, uint16_t addr, uint16_t len, uint8_t a = 0, uint8_t b = 0, uint8_t c = 0);
	void dynDciReplace(uint16_t index, uint16_t size, uint8_t pos, uint8_t value);
	void buildInitTail();
	void buildConfigure();
	void buildStop();
	void buildOffset(uint8_t resolution);
	void buildXtalk(uint8_t resolution);
	bool issueRead(uint16_t addr, uint8_t *dst, uint32_t len);
	bool issueWrite(uint16_t addr, const uint8_t *src, uint32_t len);
	const uint8_t* source(uint8_t src) const;
	void applyParam(const vl53l8cx_param_t &p);
	bool parseFrame(uint32_t nowMs);
	uint32_t nextPollAt() const;
};

} /* namespace VL53 */

#include "../src/vl53lmz.tpp"

#endif /* VL53LMZ_H_ */
