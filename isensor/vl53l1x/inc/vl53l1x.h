/*
 * vl53l1x.h
 *
 *  ST VL53L1X (4 m) and VL53L4CD (1.3 m) time-of-flight rangefinders,
 *  non-blocking state machine. The two chips share a register map and
 *  ST's "ultra lite driver" (ULD) shape, so one driver serves both;
 *  vl53l1x_param_t::chip says which is expected (or either), and the
 *  model ID read at start-up says which it is.
 *
 *  The bus is chosen by the template argument. vl53l1x<TTransport>
 *  inherits from TTransport, which must be an ISensorTransport
 *  (itransport/inc/ISensorTransport.h):
 *
 *      vl53l1x<Stm32HalI2CTransport>  tof(param, &hi2c1, VL53_I2C_ADDR, i2c1Mutex);
 *
 *  Everything after param goes to the transport's own constructor.
 *  The chip's registers have 16-bit addresses, which ISensorTransport's
 *  readRegs()/writeRegs() (8-bit) can't carry, so every access is
 *  writeBytes() (index, then data) and, for a read, writeBytes() with
 *  the index and then readBytes(): a STOP between the two, as Pololu's
 *  VL53L1X library does (ST's ULD ports use a repeated start).
 *
 *  Call main(now) every pass of the loop. It never waits on the bus:
 *  each access is one state that issues it and one that waits for it to
 *  land. When a state has nothing to do it calls sleep(), an empty stub
 *  here; xvl53l1x.h sleeps the thread, and onInt() (GPIO1's interrupt)
 *  wakes it.
 *
 *  What it does:
 *   - Soft reset (0x0000 written 0 then 1), then the firmware's boot
 *     polled (0x00E5 bit 0) for up to 1 s; NACKs while it boots are not
 *     faults. The reset is from ST's full VL53L1 API (as Pololu's library
 *     does it); the ULDs leave it out. It puts a chip that kept its power
 *     through an MCU reset (still ranging, an offset written) back to its
 *     defaults.
 *   - Model ID (0x010F): 0xEACC VL53L1X, 0xEBAA VL53L4CD; anything else,
 *     or the other chip than param.chip asks for, fails.
 *   - ST's SensorInit(): the 91 byte default configuration (0x2D..0x87),
 *     a first ranging started and its data-ready polled (the VHV
 *     calibration, up to 1 s), the interrupt cleared, ranging stopped,
 *     VHV bounds set (0x0008 = 0x09, 0x000B = 0).
 *   - The parameters, as ST's Set...() calls write them: distance mode
 *     and timing budget (a table on the L1X, computed from the chip's
 *     oscillator on the L4CD), inter-measurement period (from the PLL
 *     calibration, 0x00DE), and only if asked: ROI (L1X), offset,
 *     crosstalk, signal and sigma thresholds. Then ranging starts.
 *   - Ranging: data-ready (0x0031) polled from three quarters of a
 *     period after the last result (or at once on onInt()), then the
 *     result block (0x0089, 17 bytes) read and the interrupt cleared
 *     (0x0086 = 1). No result for two periods + 200 ms fails, and the
 *     driver starts again from the reset.
 *   - reconfigure(): stops ranging, writes the new parameters, starts again.
 *
 *  Register numbers, the default configurations, the timing tables and
 *  formulas and the range status codes are ST's, from its ULD ports in
 *  stm32duino (VL53L1X v0.0.1 of 2018, VL53L4CD v1.0.0 of 2021; BSD-3,
 *  Copyright (c) STMicroelectronics), not from the datasheets (not read
 *  here). SparkFun's copy of the L1X ULD differs in three default bytes:
 *  0x2E/0x2F (here io_2v8) and 0x5F (overwritten by the timing budget).
 *
 *  Not done: distance thresholds (GPIO1 as a window comparator),
 *  ST's offset/crosstalk calibration routines (offset and crosstalk can
 *  be set), I2C address change and several sensors on one bus (XSHUT),
 *  one-shot ranging, the temperature (VHV) update.
 *  Not yet run against a chip.
 */

#ifndef VL53L1X_H_
#define VL53L1X_H_

#include <stdint.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "ISensorTransport.h"
#include "SensorStateMachine.h"
#include "Rangefinder.h"

namespace VL53 {

#define VL53_I2C_ADDR          0x29		// both chips, 7-bit (ST writes it 0x52)
#define VL53L1X_MODEL_ID       0xEACC
#define VL53L4CD_MODEL_ID      0xEBAA

// Registers (16-bit addresses), ST's names
typedef enum vl53_reg_t{
	vl53_reg_soft_reset = 0x0000,
	vl53_reg_osc_frequency = 0x0006,			// L4CD's SetRangeTiming() reads it
	vl53_reg_vhv_loop_bound = 0x0008,
	vl53_reg_vhv_init = 0x000B,
	vl53_reg_xtalk_plane_offset = 0x0016,		// 0x16..0x1B: offset, X and Y gradients
	vl53_reg_part_to_part_offset = 0x001E,		// then inner (0x20) and outer (0x22) offsets
	vl53_reg_l4cd_0x24 = 0x0024,				// L4CD SensorInit() writes 0x0500, unnamed
	vl53_reg_config_start = 0x002D,				// the default configuration, to 0x87
	vl53_reg_pad_i2c = 0x002E,					// bit 0: I2C pulled up to AVDD, not 1.8 V
	vl53_reg_pad_gpio = 0x002F,					// bit 0: GPIO1 likewise
	vl53_reg_gpio_mux = 0x0030,					// bit 4: GPIO1 active low
	vl53_reg_gpio_status = 0x0031,				// bit 0: the interrupt line's level
	vl53_reg_phasecal_timeout = 0x004B,			// 0x14 short, 0x0A long
	vl53_reg_timeout_a = 0x005E,				// word
	vl53_reg_vcsel_a = 0x0060,
	vl53_reg_timeout_b = 0x0061,				// word
	vl53_reg_vcsel_b = 0x0063,
	vl53_reg_sigma_thresh = 0x0064,				// word, mm in 14.2
	vl53_reg_min_count_rate = 0x0066,			// word, kcps / 8
	vl53_reg_valid_phase_high = 0x0069,
	vl53_reg_intermeasurement = 0x006C,			// dword
	vl53_reg_woi_sd0 = 0x0078,					// word
	vl53_reg_initial_phase_sd0 = 0x007A,		// word
	vl53_reg_roi_centre = 0x007F,
	vl53_reg_roi_size = 0x0080,					// (Y-1) << 4 | (X-1)
	vl53_reg_interrupt_clear = 0x0086,
	vl53_reg_mode_start = 0x0087,				// 0x40 timed, 0x21 continuous (L4CD), 0 stop
	vl53_reg_result = 0x0089,					// range status, then the result block
	vl53_reg_osc_calibrate = 0x00DE,			// word, low 10 bits: the PLL
	vl53_reg_system_status = 0x00E5,			// bit 0: booted
	vl53_reg_model_id = 0x010F,					// word
	vl53_reg_optical_centre = 0x013E			// L1X: the ROI centre from NVM
}vl53_reg_t;

const uint8_t vl53_config_len = 0x87 - 0x2D + 1;	// 91
const uint8_t vl53_result_len = 17;					// 0x0089..0x0099

typedef enum vl53l1x_chip_t{
	vl53_chip_any = 0,			// whichever answers
	vl53_chip_l1x = 1,
	vl53_chip_l4cd = 2
}vl53l1x_chip_t;

// VL53L1X only (the L4CD has one)
typedef enum vl53l1x_distance_mode_t{
	vl53_mode_long = 0,			// up to 4 m in the dark, ST's default
	vl53_mode_short = 1			// up to 1.3 m, better in ambient light
}vl53l1x_distance_mode_t;

typedef struct vl53l1x_param_t{
	vl53l1x_chip_t chip;
	// The I2C and GPIO1 pads' pull-up supply: true for AVDD (2.8 V or
	// 3.3 V, the usual breakouts from Pololu, Adafruit and SparkFun),
	// false for 1.8 V (ST's default configuration).
	bool io_2v8;
	vl53l1x_distance_mode_t distance_mode;	// L1X only
	// L1X: 15 (short mode only), 20, 33, 50, 100, 200, 500; another value
	// takes the next one up (500 at most). L4CD: 10..200, held to that.
	uint16_t timing_budget_ms;
	// Between measurement starts. L1X: at least the budget (raised to it).
	// L4CD: 0 ranges continuously (back to back); otherwise more than the
	// budget (raised to budget + 1), the chip idling in between.
	uint32_t inter_measurement_ms;
	// Only written if set_offset: the chip keeps its own (from NVM) otherwise.
	bool set_offset;
	int16_t offset_mm;
	// Only written if set_xtalk: crosstalk (cover glass) in counts per second.
	bool set_xtalk;
	uint16_t xtalk_cps;
	// 0 leaves ST's defaults (sigma 90 mm L1X / 40 mm L4CD, signal 1024 kcps).
	uint16_t signal_threshold_kcps;
	uint16_t sigma_threshold_mm;
	// L1X only. 0 leaves the full 16x16 SPAD array. 4..16 each; above 10
	// in either the centre is ST's 199, else the chip's own optical centre.
	uint8_t roi_x, roi_y;
	// GPIO1 is wired to an interrupt that calls onInt(): the data-ready
	// poll then waits for it (a backstop poll a period and a half after
	// the last result). false: polled from three quarters of a period.
	bool use_interrupt;
	uint16_t poll_ms;			// between data-ready polls; 0 means 2
}vl53l1x_param_t;

// One measurement, as ST's GetResult() (L4CD) and Get...() calls (L1X)
// report it.
typedef struct vl53l1x_result_t{
	uint8_t status;				// ST's: 0 valid; see vl53_status_text(); 255 none
	uint16_t distance_mm;
	uint32_t signal_kcps;		// return signal rate
	uint32_t ambient_kcps;
	uint16_t sigma_mm;			// the distance's estimated standard deviation
	uint16_t spads;				// SPADs enabled
	uint32_t at_ms;				// when it was read
}vl53l1x_result_t;

// ST's range status, mapped from the chip's raw code as both ULDs do it.
// 0 valid; 1 sigma above threshold; 2 signal below threshold; 3 below the
// minimum range; 4 phase out of limits (likely wrapped); 5 hardware
// failure; 6 no wrap-around check (first reading); 7 wrapped target;
// 8 processing failure; 9 crosstalk failure; 10 interrupt error; 11 merged
// target; 12 signal too low; 13 (raw 13, no name); 255 anything else
// (on the L4CD, raw 24..31 come through unchanged, as ST's GetResult()
// leaves them). The meanings are ST's comments in the L4CD ULD; not all
// are certain.
inline uint8_t vl53_map_status(uint8_t raw, bool l4cd);
inline const char* vl53_status_text(uint8_t status);

// ST's timing tables and formulas, public for the tests.
// L1X: the (timeout A, timeout B) pair for a budget; false if none.
inline bool vl53l1x_budget_regs(vl53l1x_distance_mode_t dm, uint16_t budgetMs, uint16_t *a, uint16_t *b);
// L1X: SetInterMeasurementInMs()'s register value.
inline uint32_t vl53l1x_im_reg(uint16_t clockPll, uint32_t imMs);
// L4CD: SetRangeTiming()'s three register values.
inline void vl53l4cd_timing_regs(uint16_t oscFreq, uint16_t clockPll, uint32_t budgetMs, uint32_t imMs,
		uint32_t *im, uint16_t *a, uint16_t *b);

typedef enum vl53l1x_state_t{
	vl53_init_state,
	vl53_reset_lo_state,			// 0x0000 = 0: held in reset
	vl53_wait_reset_lo_state,
	vl53_reset_pause_state,
	vl53_reset_hi_state,			// 0x0000 = 1: boot
	vl53_wait_reset_hi_state,
	vl53_boot_index_state,			// 0x00E5: booted yet?
	vl53_wait_boot_index_state,
	vl53_boot_read_state,
	vl53_wait_boot_read_state,
	vl53_boot_pause_state,
	vl53_id_index_state,			// 0x010F: the model ID
	vl53_wait_id_index_state,
	vl53_id_read_state,
	vl53_wait_id_read_state,
	vl53_op_state,					// issue the next queued write
	vl53_wait_op_state,
	vl53_vhv_index_state,			// SensorInit()'s first ranging: data ready?
	vl53_wait_vhv_index_state,
	vl53_vhv_read_state,
	vl53_wait_vhv_read_state,
	vl53_vhv_pause_state,
	vl53_cal_index_state,			// the oscillator, PLL and optical centre
	vl53_wait_cal_index_state,
	vl53_cal_read_state,
	vl53_wait_cal_read_state,
	vl53_ranging_state,				// between results
	vl53_ready_index_state,			// 0x0031: data ready?
	vl53_wait_ready_index_state,
	vl53_ready_read_state,
	vl53_wait_ready_read_state,
	vl53_result_index_state,		// the 17 byte result block
	vl53_wait_result_index_state,
	vl53_result_read_state,
	vl53_wait_result_read_state,
	vl53_error_state				// pause, then start again from init
}vl53l1x_state_t;

// All times in ms.
const uint32_t vl53_bus_timeout_ms = 100;		// one bus operation, to issue or to land
const uint32_t vl53_reset_hold_ms = 1;			// in reset (ST's full API: 100 us)
const uint32_t vl53_boot_timeout_ms = 1000;		// boot, and SensorInit()'s first ranging (ST's 1000 polls of 1 ms)
const uint32_t vl53_boot_poll_ms = 1;
const uint32_t vl53_result_margin_ms = 200;		// no result in two periods + this: a fault
const uint32_t vl53_request_poll_ms = 100;		// longest sleep while reconfigure() could arrive
const uint32_t vl53_error_backoff_ms = 100;		// in vl53_error_state before starting again

template <typename TTransport>
class vl53l1x : public SensorStateMachine<TTransport, vl53l1x_state_t>, public Rangefinder {
	static_assert(std::is_base_of<ISensorTransport, TTransport>::value,
			"vl53l1x<TTransport>: TTransport must derive from ISensorTransport");
	typedef SensorStateMachine<TTransport, vl53l1x_state_t> base;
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
	template <typename... TArgs>
	explicit vl53l1x(const vl53l1x_param_t &param, TArgs&&... transportArgs);
	virtual ~vl53l1x() {}

	void main(uint32_t nowMs);

	// From GPIO1's interrupt (the edge to its active level). ISR-safe.
	void onInt() { _intPending = true; wake(); }

	// New parameters: ranging stopped, the parameters written, started
	// again. chip is not changed. Taken up by main() when ranging (or
	// at the next start).
	void reconfigure(const vl53l1x_param_t &param);

	bool newData();							// true once per result
	const vl53l1x_result_t& result() const { return _result; }	// the last one (status 255 until then)
	// mm. false until the first valid result, and while the last isn't valid (status 0).
	bool GetDistance(uint16_t *mm);

	// Rangefinder: the last result in m, NAN unless valid. Leaves newData() alone.
	float getRange() const override {
		return _result.status == 0 ? (float)_result.distance_mm / 1000.0f : NAN;
	}

	vl53l1x_chip_t chip() const { return _chip; }	// what answered; any until then
	bool ranging() const { return _state >= vl53_ranging_state && _state < vl53_error_state; }
	uint16_t budgetMs() const { return _budget; }	// as applied
	uint32_t periodMs() const;					// between results, as applied
	// Results read more than half a period late (the chip may have
	// written another over one before it was read).
	uint32_t late() const { return _late; }

protected:
	void onFail() override;
	// Wakes the thread sleeping in sleep(); onInt() calls it. xvl53l1x.h
	// overrides it (and sleep()).
	virtual void wake() {}
	// True when main() has something to do at once (xvl53l1x.h checks it before sleeping).
	bool workPending() const { return _intPending || _reconfigure; }

private:
	struct Op{ uint16_t reg; uint8_t len; const uint8_t *src; uint32_t value; };
	static const uint8_t kMaxOps = 32;

	vl53l1x_param_t _req;			// as asked
	vl53l1x_param_t _param;			// as applied: held to the chip's limits
	vl53l1x_param_t _next;			// reconfigure()'s, taken up when ranging
	volatile bool _reconfigure;
	volatile bool _intPending;
	vl53l1x_chip_t _chip;
	vl53l1x_result_t _result;
	bool _newData;
	bool _dropNext;					// the L4CD's first result after a start is dropped, as ST's StartRanging() does
	bool _starting;					// the queued writes end with a start
	uint8_t _intActive;				// GPIO1 status bit 0 when data is ready
	uint16_t _budget;
	uint32_t _period;
	uint32_t _phaseStart;			// boot, VHV, or the last result
	uint32_t _late;
	uint32_t _pollAt;				// when data-ready is polled next
	uint8_t _calStep;
	uint16_t _oscFreq, _clockPll;
	uint8_t _opticalCentre;

	Op _ops[kMaxOps];
	uint8_t _opCount, _opNext;
	vl53l1x_state_t _afterOps;

	// The transport fills these in after main() has returned, so they
	// have to be members and not locals.
	uint8_t _tx[ISensorTransport::kMaxWriteLen];
	uint8_t _rx[vl53_result_len];
	uint8_t _config[vl53_config_len];

	bool settled(uint32_t nowMs, uint32_t ms, vl53l1x_state_t next);
	bool sendIndex(uint16_t reg);
	void clearOps() { _opCount = 0; _opNext = 0; }
	void queue(uint16_t reg, uint8_t len, uint32_t value);
	void queueBlock(uint16_t reg, uint8_t len, const uint8_t *src);
	void runOps(vl53l1x_state_t after, uint32_t nowMs);
	void queueInit();				// the default configuration and the VHV ranging start
	void queueInitTail();			// after the VHV ranging
	void queueConfig();				// the parameters and the start
	void applyParam(const vl53l1x_param_t &p);
	void convert(uint32_t nowMs);
	uint32_t nextPollAt() const;
};

} /* namespace VL53 */

#include "../src/vl53l1x.tpp"

#endif /* VL53L1X_H_ */
