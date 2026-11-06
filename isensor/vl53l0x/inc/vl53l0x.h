/*
 * vl53l0x.h
 *
 *  ST VL53L0X time-of-flight rangefinder (up to about 2 m), non-blocking
 *  state machine.
 *
 *  The bus is chosen by the template argument. vl53l0x<TTransport>
 *  inherits from TTransport, which must be an ISensorTransport
 *  (itransport/inc/ISensorTransport.h):
 *
 *      vl53l0x<Stm32HalI2CTransport>  tof(param, &hi2c1, VL53L0X_I2C_ADDR, i2c1Mutex);
 *
 *  Everything after param goes to the transport's own constructor. The
 *  chip's registers have 8-bit addresses: readRegs()/writeRegs().
 *
 *  Call main(now) every pass of the loop. It never waits on the bus:
 *  each access is one state that issues it and one that waits for it to
 *  land. When a state has nothing to do it calls sleep(), an empty stub
 *  here; xvl53l0x.h sleeps the thread, and onInt() (GPIO1's interrupt)
 *  wakes it.
 *
 *  ST publishes no register map for this chip: what to write comes from
 *  ST's API (STSW-IMG005), which is large. This driver follows Pololu's
 *  vl53l0x-arduino (v1.3.1, MIT; itself from ST's API, BSD-3), checked
 *  step by step against ST's API as stm32duino and Adafruit carry it:
 *   - The model ID (0xC0 = 0xEE) read before anything is written. Once
 *     a VL53L0X has answered, a start after a failure first selects page
 *     0 (0xFF = 0: a script cut short can leave another page, where 0xC0
 *     reads something else), and an ID of 0 (still in reset) is reset again.
 *   - ST's VL53L0X_ResetDevice(): 0xBF = 0, 0xC0 polled until it reads 0,
 *     0xBF = 1, 0xC0 polled until it doesn't (500 ms each). Pololu
 *     leaves this out; it stops a chip that kept ranging through an MCU
 *     reset.
 *   - Pololu's init(): the pads at 2.8 V if io_2v8 (0x89 bit 0), the
 *     "stop variable" read (0x91, page 1), the MSRC and pre-range limit
 *     checks off (0x60 |= 0x12), the signal rate limit 0.25 MCPS, the
 *     reference SPAD count and type read from NVM (0x83 handshake, 0x92,
 *     page 7) and the reference SPAD map (0xB0..0xB5) cut to them, ST's
 *     80 tuning writes (ST's DefaultTuningSettings, identical), GPIO1 on
 *     a new sample, active low, the timing budget recomputed for the
 *     sequence steps 0xE8, and the VHV and phase calibrations.
 *   - The parameters, as Pololu's setSignalRateLimit(),
 *     setVcselPulsePeriod() (pre-range, then final range, each followed
 *     by a phase calibration) and setMeasurementTimingBudget() leave the
 *     chip, then startContinuous(): back to back, or timed every
 *     inter_measurement_ms (0x04 = ms x 0xF8, the oscillator).
 *     The timing arithmetic is Pololu's, integer for integer
 *     (vl53l0x_timing_t below).
 *   - Ranging: 0x13 (bits 0..2) polled from three quarters of a period
 *     after the last result (or at once on onInt()), then 12 bytes from
 *     0x14 read as ST's GetRangingMeasurementData() reads them, the
 *     interrupt cleared (0x0B = 1). No result for two periods + 200 ms
 *     fails, and the driver starts again from the reset.
 *   - Every poll has a timeout (Pololu's has none by default).
 *
 *  Range status: ST's PAL status from the chip's code ((0x14 & 0x78) >> 3,
 *  11 is a good range) as VL53L0X_get_pal_range_status() maps it, without
 *  the sigma, signal-reference-clip and range-ignore checks ST's API
 *  works out in software (its sigma estimate is not done here). A chip
 *  that sees nothing reports a range of 8190 or 8191 mm (general
 *  knowledge), usually with status 2 (signal fail) or 4.
 *
 *  Not done: single-shot ranging, distance thresholds on GPIO1, offset
 *  and crosstalk calibration (ST's API does them in software), I2C
 *  address change and several sensors on one bus (XSHUT), ST's sigma
 *  estimate and its limit checks.
 *  Not yet run against a chip.
 */

#ifndef VL53L0X_H_
#define VL53L0X_H_

#include <stdint.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "ISensorTransport.h"
#include "SensorStateMachine.h"
#include "Rangefinder.h"

namespace VL53 {

#define VL53L0X_I2C_ADDR       0x29		// 7-bit (ST writes it 0x52)
#define VL53L0X_MODEL_ID       0xEE

// The timing registers' arithmetic, Pololu's (from ST's API), on a copy
// of the six registers it reads. Public for the tests.
struct vl53l0x_timing_t {
	uint8_t seq;			// 0x01 SYSTEM_SEQUENCE_CONFIG
	uint8_t msrc;			// 0x46 MSRC_CONFIG_TIMEOUT_MACROP
	uint8_t preVcsel;		// 0x50 PRE_RANGE_CONFIG_VCSEL_PERIOD
	uint16_t preTimeout;	// 0x51 PRE_RANGE_CONFIG_TIMEOUT_MACROP (word)
	uint8_t finalVcsel;		// 0x70 FINAL_RANGE_CONFIG_VCSEL_PERIOD
	uint16_t finalTimeout;	// 0x71 FINAL_RANGE_CONFIG_TIMEOUT_MACROP (word)
	uint32_t budgetUs;		// Pololu's measurement_timing_budget_us

	static uint16_t decodeTimeout(uint16_t reg);
	static uint16_t encodeTimeout(uint32_t mclks);
	static uint32_t mclksToUs(uint16_t mclks, uint8_t vcselPclks);
	static uint32_t usToMclks(uint32_t us, uint8_t vcselPclks);
	static uint8_t decodeVcsel(uint8_t reg) { return (uint8_t)((reg + 1) << 1); }
	static uint8_t encodeVcsel(uint8_t pclks) { return (uint8_t)((pclks >> 1) - 1); }

	uint32_t getBudget();					// getMeasurementTimingBudget(); stores it too
	bool setBudget(uint32_t us);			// setMeasurementTimingBudget(): finalTimeout, budgetUs
	// setVcselPulsePeriod()'s registers: pre-range 12..18, final range
	// 8..14, even. false (nothing changed) for any other period.
	bool setPreVcsel(uint8_t pclks);
	bool setFinalVcsel(uint8_t pclks);

private:
	struct Steps { bool tcc, msrc, dss, pre, fin; };
	struct Timeouts { uint16_t preVcsel, finalVcsel, msrcMclks, preMclks, finalMclks; uint32_t msrcUs, preUs, finalUs; };
	Steps steps() const;
	Timeouts timeouts(const Steps &e) const;
};

typedef struct vl53l0x_param_t{
	// The I2C pads' supply: true for 2.8 V (the usual breakouts from
	// Pololu, Adafruit and SparkFun, whose regulator gives the chip
	// 2.8 V), false for 1.8 V (the chip's reset value). Pololu's init()
	// defaults to true.
	bool io_2v8;
	// Return signal rate limit, kcps. 0 leaves Pololu's 250 (0.25 MCPS);
	// Pololu's long range example uses 100. Up to 511990.
	uint32_t signal_limit_kcps;
	// VCSEL pulse periods, PCLKs. 0 leaves 14 (pre-range) and 10 (final
	// range); Pololu's long range example uses 18 and 14. Pre-range
	// 12, 14, 16, 18; final range 8, 10, 12, 14; anything else is left.
	uint8_t pre_vcsel_pclks;
	uint8_t final_vcsel_pclks;
	// The measurement's timing budget, us. 0 leaves what init() gives
	// (about 33 ms); 20000 is Pololu's high speed, 200000 its high
	// accuracy example. Too short for the steps: left as it was.
	uint32_t timing_budget_us;
	// Between measurement starts, ms. 0 ranges back to back (a result
	// every timing budget). Otherwise timed, the chip idling between.
	uint32_t inter_measurement_ms;
	// GPIO1 is wired to an interrupt that calls onInt() (falling edge:
	// it is set active low): the poll then waits for it (a backstop poll
	// a period and a half after the last result). false: polled from
	// three quarters of a period.
	bool use_interrupt;
	uint16_t poll_ms;			// between polls; 0 means 2
}vl53l0x_param_t;

// One measurement, as ST's GetRangingMeasurementData() reads it.
typedef struct vl53l0x_result_t{
	uint8_t status;				// ST's PAL status: 0 valid, see vl53l0x_status_text(); 255 none
	uint8_t device_status;		// the chip's own code, (0x14 & 0x78) >> 3; 11 a good range
	uint16_t distance_mm;
	uint32_t signal_kcps;		// return signal rate (9.7 MCPS from the chip)
	uint32_t ambient_kcps;
	uint16_t spads;				// effective return SPADs (8.8 from the chip, whole part)
	uint32_t at_ms;				// when it was read
}vl53l0x_result_t;

// VL53L0X_get_pal_range_status()'s map, without its software checks
inline uint8_t vl53l0x_map_status(uint8_t reg14);
// 0 valid, 1 sigma fail, 2 signal fail, 3 min range fail, 4 phase fail,
// 5 hardware fail, 255 none
inline const char* vl53l0x_status_text(uint8_t status);

// The start-up and set-up are scripts: steps in tables (flash), each
// one bus access (a read-modify-write two), run by the states below.
typedef enum vl53l0x_kind_t : uint8_t {
	vl53l0x_k_w,		// reg = val
	vl53l0x_k_wv8,		// reg = var[val], one byte
	vl53l0x_k_wv16,		// reg = var[val], big-endian word
	vl53l0x_k_wv32,		// reg = var[val], big-endian dword
	vl53l0x_k_wref,		// reg = the six byte reference SPAD map
	vl53l0x_k_or,		// reg |= val (read, then written)
	vl53l0x_k_and,		// reg &= val
	vl53l0x_k_or_2v8,	// reg |= val, only with io_2v8
	vl53l0x_k_rd,		// var[val] = reg
	vl53l0x_k_rd16,		// var[val] = reg's word
	vl53l0x_k_rdref,	// the reference SPAD map = six bytes from reg
	vl53l0x_k_poll_nz,	// read reg until it isn't 0
	vl53l0x_k_poll_z,	// read reg until it is 0
	vl53l0x_k_poll_int,	// read reg until bits 0..2 aren't all 0
	vl53l0x_k_hook		// hook(val): work out what's next
}vl53l0x_kind_t;

typedef struct vl53l0x_op_t{ uint8_t kind, reg, val; }vl53l0x_op_t;

// The values the scripts read or write that aren't constants
typedef enum vl53l0x_var_t : uint8_t {
	vl53l0x_v_id, vl53l0x_v_stop, vl53l0x_v_spad, vl53l0x_v_signal, vl53l0x_v_osc, vl53l0x_v_im,
	vl53l0x_v_seq, vl53l0x_v_msrc, vl53l0x_v_prevcsel, vl53l0x_v_preto, vl53l0x_v_finalvcsel, vl53l0x_v_finalto,
	vl53l0x_v_new_preto, vl53l0x_v_final_pre, vl53l0x_v_final_vcsel, vl53l0x_v_final_final, vl53l0x_v_final_budget,
	vl53l0x_var_count
}vl53l0x_var_t;

typedef enum vl53l0x_hook_t : uint8_t {
	vl53l0x_h_id,			// after the reset: the model ID again
	vl53l0x_h_spadmap,		// the reference SPAD map cut to the count and type
	vl53l0x_h_init_budget,	// the timing budget recomputed for steps 0xE8
	vl53l0x_h_init_done,	// init() done: the parameters' script
	vl53l0x_h_im,			// the inter-measurement period x the oscillator
	vl53l0x_h_ranging		// started
}vl53l0x_hook_t;

typedef enum vl53l0x_state_t{
	vl53l0x_init_state,
	vl53l0x_unpage_state,			// 0xFF = 0, once it has been seen: a script cut short may have left another page
	vl53l0x_wait_unpage_state,
	vl53l0x_id_state,				// 0xC0 before anything is written
	vl53l0x_wait_id_state,
	vl53l0x_op_state,				// the script: issue the next step
	vl53l0x_wait_op_state,
	vl53l0x_rmw_write_state,		// the write half of a read-modify-write
	vl53l0x_wait_rmw_write_state,
	vl53l0x_poll_pause_state,		// between polls of a script step
	vl53l0x_ranging_state,			// between results
	vl53l0x_ready_state,			// 0x13: a new sample?
	vl53l0x_wait_ready_state,
	vl53l0x_result_state,			// 12 bytes from 0x14
	vl53l0x_wait_result_state,
	vl53l0x_clear_state,			// 0x0B = 1
	vl53l0x_wait_clear_state,
	vl53l0x_error_state				// pause, then start again from init
}vl53l0x_state_t;

// All times in ms.
const uint32_t vl53l0x_bus_timeout_ms = 100;	// one bus operation, to issue or to land
const uint32_t vl53l0x_poll_timeout_ms = 500;	// the reset, the SPAD handshake, each calibration
const uint32_t vl53l0x_script_poll_ms = 1;		// between those polls
const uint32_t vl53l0x_result_margin_ms = 200;	// no result in two periods + this: a fault
const uint32_t vl53l0x_request_poll_ms = 100;	// longest sleep while reconfigure() could arrive
const uint32_t vl53l0x_error_backoff_ms = 100;	// in vl53l0x_error_state before starting again

template <typename TTransport>
class vl53l0x : public SensorStateMachine<TTransport, vl53l0x_state_t>, public Rangefinder {
	static_assert(std::is_base_of<ISensorTransport, TTransport>::value,
			"vl53l0x<TTransport>: TTransport must derive from ISensorTransport");
	typedef SensorStateMachine<TTransport, vl53l0x_state_t> base;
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
	explicit vl53l0x(const vl53l0x_param_t &param, TArgs&&... transportArgs);
	virtual ~vl53l0x() {}

	void main(uint32_t nowMs);

	// From GPIO1's interrupt (falling edge). ISR-safe.
	void onInt() { _intPending = true; wake(); }

	// New parameters: ranging stopped, set again from the chip's reset
	// (the VCSEL periods and budget build on each other, so the driver
	// starts over rather than changing them in place). Taken up by
	// main() when ranging (or at the next start).
	void reconfigure(const vl53l0x_param_t &param);

	bool newData();							// true once per result
	const vl53l0x_result_t& result() const { return _result; }	// the last one (status 255 until then)
	// mm. false until the first valid result, and while the last isn't valid (status 0).
	bool GetDistance(uint16_t *mm);

	// Rangefinder: the last result in m, NAN unless valid. Leaves newData() alone.
	float getRange() const override {
		return _result.status == 0 ? (float)_result.distance_mm / 1000.0f : NAN;
	}

	bool ranging() const { return _state >= vl53l0x_ranging_state && _state < vl53l0x_error_state; }
	uint32_t budgetUs() const { return _timing.budgetUs; }	// as applied
	uint32_t periodMs() const { return _period; }			// between results, as applied
	uint8_t spadCount() const { return _spadInfo & 0x7F; }	// the reference SPADs from NVM
	bool spadAperture() const { return (_spadInfo & 0x80) != 0; }
	// Results read more than half a period late (the chip may have
	// written another over one before it was read).
	uint32_t late() const { return _late; }

protected:
	void onFail() override;
	virtual void wake() {}
	bool workPending() const { return _intPending || _reconfigure; }

private:
	typedef vl53l0x_op_t Op;
	static const uint8_t kMaxDyn = 48;

	vl53l0x_param_t _param;
	vl53l0x_param_t _next;
	volatile bool _reconfigure;
	volatile bool _intPending;
	bool _known;				// a VL53L0X answered here since start-up
	vl53l0x_result_t _result;
	bool _newData;
	uint8_t _spadInfo;
	vl53l0x_timing_t _timing;
	uint32_t _period;
	uint32_t _phaseStart;		// a poll's start, or the last result
	uint32_t _pollAt;
	uint32_t _late;
	uint32_t _var[vl53l0x_var_count];
	uint32_t _pollStart;		// when the script's current poll began
	bool _polling;

	const Op *_script;			// the steps being run (flash, or _dyn)
	uint8_t _step;
	uint8_t _rmw;				// the read-modify-write's new value
	Op _dyn[kMaxDyn];			// steps built from the parameters
	uint8_t _dynCount;

	// The transport fills these in after main() has returned, so they
	// have to be members and not locals.
	uint8_t _rx[12];
	uint8_t _refMap[6];

	bool settled(uint32_t nowMs, uint32_t ms, vl53l0x_state_t next);
	void run(const Op *script, uint32_t nowMs);
	void nextStep(uint32_t nowMs);
	void issueStep(uint32_t nowMs);
	void landStep(uint32_t nowMs);
	void hook(uint8_t which, uint32_t nowMs);
	void dyn(uint8_t kind, uint8_t reg, uint8_t val);
	void buildConfig();
	void applyParam(const vl53l0x_param_t &p);
	void convert(uint32_t nowMs);
	uint32_t nextPollAt() const;
};

} /* namespace VL53 */

#include "../src/vl53l0x.tpp"

#endif /* VL53L0X_H_ */
