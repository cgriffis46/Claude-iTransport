/*
 * vl53l8cx.h
 *
 *  ST VL53L8CX multizone time-of-flight sensor (4x4 or 8x8 zones, up to
 *  four targets a zone), non-blocking state machine, on SPI.
 *
 *  The bus is chosen by the template argument. vl53l8cx<TTransport, N>
 *  inherits from TTransport, which must be an iBlockTransport
 *  (itransport/inc/iBlockTransport.h): a 2-byte address as the header, the
 *  data after it, under one chip-select (SPI mode 3, MSB first):
 *
 *      vl53l8cx<Stm32HalSpiBlockTransport, 2> tof(param, &hspi1, TOF_CS_GPIO_Port, TOF_CS_Pin, spi1Mutex);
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
 *  address, external sync, I2C. Not run against a chip; ST's datasheet not
 *  read (ST's code is the reference).
 */

#ifndef VL53L8CX_H_
#define VL53L8CX_H_

#include <stdint.h>
#include <string.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "iBlockTransport.h"
#include "SensorStateMachine.h"
#include "Rangefinder.h"
#include "Vl53l8cxBuffers.h"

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

typedef enum vl53l8cx_hook_t : uint8_t {
	vl53l8cx_h_checksum,		// the firmware's checksum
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
const uint32_t vl53l8cx_bus_timeout_ms = 200;		// one transfer (a 4 KB firmware piece at 1 MHz takes 33)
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

template <typename TTransport, uint8_t N = 1>
class vl53l8cx : public SensorStateMachine<TTransport, vl53l8cx_state_t>, public Rangefinder {
	static_assert(std::is_base_of<iBlockTransport, TTransport>::value,
			"vl53l8cx<TTransport>: TTransport must derive from iBlockTransport");
	static_assert(N >= 1 && N <= 4, "vl53l8cx<TTransport, N>: 1..4 targets per zone");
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
	explicit vl53l8cx(const vl53l8cx_param_t &param, TArgs&&... transportArgs);
	virtual ~vl53l8cx() {}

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
	uint32_t _corrupt, _late;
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

#include "../src/vl53l8cx.tpp"

#endif /* VL53L8CX_H_ */
