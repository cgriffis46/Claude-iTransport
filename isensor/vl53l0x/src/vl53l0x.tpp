/*
 * vl53l0x.tpp
 *
 *  vl53l0x's member definitions, its scripts and Pololu's timing
 *  arithmetic. vl53l0x.h includes this file at its end, since templates
 *  have to be visible wherever they are used: include vl53l0x.h, not
 *  this file.
 */

#ifndef VL53L0X_TPP_
#define VL53L0X_TPP_

#include <string.h>
#include "../inc/vl53l0x.h"

namespace VL53 {

// ---- the scripts (Pololu's vl53l0x-arduino v1.3.1, MIT, and ST's API) ----

#define VL53L0X_W(r, v)      {vl53l0x_k_w, r, v}
#define VL53L0X_OP(k, r, v)  {vl53l0x_k_##k, r, v}

// ST's VL53L0X_ResetDevice()
static const vl53l0x_op_t vl53l0x_reset_script[] = {
	VL53L0X_W(0xBF, 0x00),					// SOFT_RESET_GO2_SOFT_RESET_N: in reset
	VL53L0X_OP(poll_z, 0xC0, 0),			// the model ID reads 0 while it is
	VL53L0X_W(0xBF, 0x01),					// out of reset
	VL53L0X_OP(poll_nz, 0xC0, 0),			// booted
	VL53L0X_OP(rd, 0xC0, vl53l0x_v_id),
	VL53L0X_OP(hook, 0, vl53l0x_h_id)
};

// Pololu's init()
static const vl53l0x_op_t vl53l0x_init_script[] = {
	VL53L0X_OP(or_2v8, 0x89, 0x01),			// VHV_CONFIG_PAD_SCL_SDA__EXTSUP_HV: 2.8 V pads
	VL53L0X_W(0x88, 0x00),					// I2C standard mode
	VL53L0X_W(0x80, 0x01), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x00, 0x00),
	VL53L0X_OP(rd, 0x91, vl53l0x_v_stop),	// the stop variable (page 1)
	VL53L0X_W(0x00, 0x01), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x80, 0x00),
	VL53L0X_OP(or, 0x60, 0x12),				// MSRC_CONFIG_CONTROL: MSRC and pre-range limit checks off
	VL53L0X_OP(wv16, 0x44, vl53l0x_v_signal),	// FINAL_RANGE_CONFIG_MIN_COUNT_RATE_RTN_LIMIT: 0.25 MCPS
	VL53L0X_W(0x01, 0xFF),					// SYSTEM_SEQUENCE_CONFIG
	// getSpadInfo(): the reference SPAD count and type from NVM (page 7)
	VL53L0X_W(0x80, 0x01), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x00, 0x00),
	VL53L0X_W(0xFF, 0x06), VL53L0X_OP(or, 0x83, 0x04),
	VL53L0X_W(0xFF, 0x07), VL53L0X_W(0x81, 0x01), VL53L0X_W(0x80, 0x01), VL53L0X_W(0x94, 0x6B),
	VL53L0X_W(0x83, 0x00), VL53L0X_OP(poll_nz, 0x83, 0),
	VL53L0X_W(0x83, 0x01), VL53L0X_OP(rd, 0x92, vl53l0x_v_spad),
	VL53L0X_W(0x81, 0x00), VL53L0X_W(0xFF, 0x06), VL53L0X_OP(and, 0x83, 0xFB),
	VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x00, 0x01), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x80, 0x00),
	// The reference SPADs: the NVM's map cut to that count and type
	VL53L0X_OP(rdref, 0xB0, 0),				// GLOBAL_CONFIG_SPAD_ENABLES_REF_0..5
	VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x4F, 0x00), VL53L0X_W(0x4E, 0x2C), VL53L0X_W(0xFF, 0x00),
	VL53L0X_W(0xB6, 0xB4),					// GLOBAL_CONFIG_REF_EN_START_SELECT
	VL53L0X_OP(hook, 0, vl53l0x_h_spadmap),
	VL53L0X_OP(wref, 0xB0, 0),
	// ST's DefaultTuningSettings (vl53l0x_tuning.h), as Pololu writes them
	VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x00, 0x00), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x09, 0x00),
	VL53L0X_W(0x10, 0x00), VL53L0X_W(0x11, 0x00), VL53L0X_W(0x24, 0x01), VL53L0X_W(0x25, 0xFF),
	VL53L0X_W(0x75, 0x00), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x4E, 0x2C), VL53L0X_W(0x48, 0x00),
	VL53L0X_W(0x30, 0x20), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x30, 0x09), VL53L0X_W(0x54, 0x00),
	VL53L0X_W(0x31, 0x04), VL53L0X_W(0x32, 0x03), VL53L0X_W(0x40, 0x83), VL53L0X_W(0x46, 0x25),
	VL53L0X_W(0x60, 0x00), VL53L0X_W(0x27, 0x00), VL53L0X_W(0x50, 0x06), VL53L0X_W(0x51, 0x00),
	VL53L0X_W(0x52, 0x96), VL53L0X_W(0x56, 0x08), VL53L0X_W(0x57, 0x30), VL53L0X_W(0x61, 0x00),
	VL53L0X_W(0x62, 0x00), VL53L0X_W(0x64, 0x00), VL53L0X_W(0x65, 0x00), VL53L0X_W(0x66, 0xA0),
	VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x22, 0x32), VL53L0X_W(0x47, 0x14), VL53L0X_W(0x49, 0xFF),
	VL53L0X_W(0x4A, 0x00), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x7A, 0x0A), VL53L0X_W(0x7B, 0x00),
	VL53L0X_W(0x78, 0x21), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x23, 0x34), VL53L0X_W(0x42, 0x00),
	VL53L0X_W(0x44, 0xFF), VL53L0X_W(0x45, 0x26), VL53L0X_W(0x46, 0x05), VL53L0X_W(0x40, 0x40),
	VL53L0X_W(0x0E, 0x06), VL53L0X_W(0x20, 0x1A), VL53L0X_W(0x43, 0x40), VL53L0X_W(0xFF, 0x00),
	VL53L0X_W(0x34, 0x03), VL53L0X_W(0x35, 0x44), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x31, 0x04),
	VL53L0X_W(0x4B, 0x09), VL53L0X_W(0x4C, 0x05), VL53L0X_W(0x4D, 0x04), VL53L0X_W(0xFF, 0x00),
	VL53L0X_W(0x44, 0x00), VL53L0X_W(0x45, 0x20), VL53L0X_W(0x47, 0x08), VL53L0X_W(0x48, 0x28),
	VL53L0X_W(0x67, 0x00), VL53L0X_W(0x70, 0x04), VL53L0X_W(0x71, 0x01), VL53L0X_W(0x72, 0xFE),
	VL53L0X_W(0x76, 0x00), VL53L0X_W(0x77, 0x00), VL53L0X_W(0xFF, 0x01), VL53L0X_W(0x0D, 0x01),
	VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x80, 0x01), VL53L0X_W(0x01, 0xF8), VL53L0X_W(0xFF, 0x01),
	VL53L0X_W(0x8E, 0x01), VL53L0X_W(0x00, 0x01), VL53L0X_W(0xFF, 0x00), VL53L0X_W(0x80, 0x00),
	// GPIO1: a new sample, active low; the interrupt cleared
	VL53L0X_W(0x0A, 0x04),					// SYSTEM_INTERRUPT_CONFIG_GPIO
	VL53L0X_OP(and, 0x84, 0xEF),			// GPIO_HV_MUX_ACTIVE_HIGH: bit 4 cleared
	VL53L0X_W(0x0B, 0x01),					// SYSTEM_INTERRUPT_CLEAR
	// The timing budget, for the steps 0xE8: Pololu's get, then set
	VL53L0X_OP(rd, 0x01, vl53l0x_v_seq),
	VL53L0X_OP(rd, 0x46, vl53l0x_v_msrc),
	VL53L0X_OP(rd, 0x50, vl53l0x_v_prevcsel),
	VL53L0X_OP(rd16, 0x51, vl53l0x_v_preto),
	VL53L0X_OP(rd, 0x70, vl53l0x_v_finalvcsel),
	VL53L0X_OP(rd16, 0x71, vl53l0x_v_finalto),
	VL53L0X_OP(hook, 0, vl53l0x_h_init_budget),
	VL53L0X_W(0x01, 0xE8),
	VL53L0X_OP(wv16, 0x71, vl53l0x_v_finalto),
	// performSingleRefCalibration(): VHV, then phase
	VL53L0X_W(0x01, 0x01), VL53L0X_W(0x00, 0x41), VL53L0X_OP(poll_int, 0x13, 0),
	VL53L0X_W(0x0B, 0x01), VL53L0X_W(0x00, 0x00),
	VL53L0X_W(0x01, 0x02), VL53L0X_W(0x00, 0x01), VL53L0X_OP(poll_int, 0x13, 0),
	VL53L0X_W(0x0B, 0x01), VL53L0X_W(0x00, 0x00),
	VL53L0X_W(0x01, 0xE8),
	VL53L0X_OP(hook, 0, vl53l0x_h_init_done)
};

#undef VL53L0X_W
#undef VL53L0X_OP

// ---- the timing arithmetic (Pololu's, integer type for integer type) ----

inline uint16_t vl53l0x_timing_t::decodeTimeout(uint16_t reg){
	// (LSByte * 2^MSByte) + 1. A shift of 16 or more leaves nothing of a
	// 16-bit value (Pololu's int shift is undefined from 32).
	const unsigned shift = (unsigned)((reg & 0xFF00) >> 8);
	const uint16_t v = shift >= 16 ? 0 : (uint16_t)((reg & 0x00FF) << shift);
	return (uint16_t)(v + 1);
}

inline uint16_t vl53l0x_timing_t::encodeTimeout(uint32_t mclks){
	if(mclks == 0) return 0;
	uint32_t ls = mclks - 1;
	uint16_t ms = 0;
	while((ls & 0xFFFFFF00u) > 0){
		ls >>= 1;
		ms++;
	}
	return (uint16_t)((ms << 8) | (ls & 0xFF));
}

// calcMacroPeriod(): ns
static inline uint32_t vl53l0x_macro_ns(uint8_t vcselPclks){
	return (((uint32_t)2304 * vcselPclks * 1655) + 500) / 1000;
}

inline uint32_t vl53l0x_timing_t::mclksToUs(uint16_t mclks, uint8_t vcselPclks){
	const uint32_t macro = vl53l0x_macro_ns(vcselPclks);
	return ((mclks * macro) + 500) / 1000;
}

inline uint32_t vl53l0x_timing_t::usToMclks(uint32_t us, uint8_t vcselPclks){
	const uint32_t macro = vl53l0x_macro_ns(vcselPclks);
	return macro == 0 ? 0 : (((us * 1000) + (macro / 2)) / macro);
}

inline vl53l0x_timing_t::Steps vl53l0x_timing_t::steps() const{
	Steps e;
	e.tcc = (seq >> 4) & 1;
	e.dss = (seq >> 3) & 1;
	e.msrc = (seq >> 2) & 1;
	e.pre = (seq >> 6) & 1;
	e.fin = (seq >> 7) & 1;
	return e;
}

inline vl53l0x_timing_t::Timeouts vl53l0x_timing_t::timeouts(const Steps &e) const{
	Timeouts t;
	t.preVcsel = decodeVcsel(preVcsel);
	t.msrcMclks = (uint16_t)(msrc + 1);
	t.msrcUs = mclksToUs(t.msrcMclks, (uint8_t)t.preVcsel);
	t.preMclks = decodeTimeout(preTimeout);
	t.preUs = mclksToUs(t.preMclks, (uint8_t)t.preVcsel);
	t.finalVcsel = decodeVcsel(finalVcsel);
	t.finalMclks = decodeTimeout(finalTimeout);
	if(e.pre) t.finalMclks = (uint16_t)(t.finalMclks - t.preMclks);
	t.finalUs = mclksToUs(t.finalMclks, (uint8_t)t.finalVcsel);
	return t;
}

// getMeasurementTimingBudget()'s overheads, us
static const uint32_t vl53l0x_start_overhead = 1910, vl53l0x_end_overhead = 960, vl53l0x_msrc_overhead = 660,
	vl53l0x_tcc_overhead = 590, vl53l0x_dss_overhead = 690, vl53l0x_pre_overhead = 660, vl53l0x_final_overhead = 550;

inline uint32_t vl53l0x_timing_t::getBudget(){
	const Steps e = steps();
	const Timeouts t = timeouts(e);
	uint32_t us = vl53l0x_start_overhead + vl53l0x_end_overhead;
	if(e.tcc) us += t.msrcUs + vl53l0x_tcc_overhead;
	if(e.dss) us += 2 * (t.msrcUs + vl53l0x_dss_overhead);
	else if(e.msrc) us += t.msrcUs + vl53l0x_msrc_overhead;
	if(e.pre) us += t.preUs + vl53l0x_pre_overhead;
	if(e.fin) us += t.finalUs + vl53l0x_final_overhead;
	budgetUs = us;
	return us;
}

inline bool vl53l0x_timing_t::setBudget(uint32_t us){
	const Steps e = steps();
	const Timeouts t = timeouts(e);
	uint32_t used = vl53l0x_start_overhead + vl53l0x_end_overhead;
	if(e.tcc) used += t.msrcUs + vl53l0x_tcc_overhead;
	if(e.dss) used += 2 * (t.msrcUs + vl53l0x_dss_overhead);
	else if(e.msrc) used += t.msrcUs + vl53l0x_msrc_overhead;
	if(e.pre) used += t.preUs + vl53l0x_pre_overhead;
	if(e.fin){
		used += vl53l0x_final_overhead;
		if(used > us) return false;		// too short for the steps
		uint32_t mclks = usToMclks(us - used, (uint8_t)t.finalVcsel);
		if(e.pre) mclks += t.preMclks;
		finalTimeout = encodeTimeout(mclks);
		budgetUs = us;
	}
	return true;
}

inline bool vl53l0x_timing_t::setPreVcsel(uint8_t pclks){
	if(pclks != 12 && pclks != 14 && pclks != 16 && pclks != 18) return false;
	const Timeouts t = timeouts(steps());	// as they were
	preVcsel = encodeVcsel(pclks);
	const uint16_t newPre = (uint16_t)usToMclks(t.preUs, pclks);
	preTimeout = encodeTimeout(newPre);
	const uint16_t newMsrc = (uint16_t)usToMclks(t.msrcUs, pclks);
	msrc = (uint8_t)((newMsrc > 256) ? 255 : (newMsrc - 1));
	return true;
}

inline bool vl53l0x_timing_t::setFinalVcsel(uint8_t pclks){
	if(pclks != 8 && pclks != 10 && pclks != 12 && pclks != 14) return false;
	const Steps e = steps();
	const Timeouts t = timeouts(e);
	finalVcsel = encodeVcsel(pclks);
	uint16_t newFinal = (uint16_t)usToMclks(t.finalUs, pclks);
	if(e.pre) newFinal = (uint16_t)(newFinal + t.preMclks);
	finalTimeout = encodeTimeout(newFinal);
	return true;
}

// ---- results ----

inline uint8_t vl53l0x_map_status(uint8_t reg14){
	const uint8_t s = (uint8_t)((reg14 & 0x78) >> 3);
	if(s == 0 || s == 5 || s == 7 || s == 12 || s == 13 || s == 14 || s == 15) return 255;	// none
	if(s == 1 || s == 2 || s == 3) return 5;	// hardware fail
	if(s == 6 || s == 9) return 4;				// phase fail
	if(s == 8 || s == 10) return 3;				// min range fail
	if(s == 4) return 2;						// signal fail
	return 0;									// 11: a good range
}

inline const char* vl53l0x_status_text(uint8_t status){
	switch(status){
	case 0: return "valid";
	case 1: return "sigma fail";
	case 2: return "signal fail";
	case 3: return "min range fail";
	case 4: return "phase fail";
	case 5: return "hardware fail";
	default: return "none";
	}
}

// ---- the driver ----

template <typename TTransport>
template <typename... TArgs>
vl53l0x<TTransport>::vl53l0x(const vl53l0x_param_t &param, TArgs&&... transportArgs)
	: base(vl53l0x_init_state, vl53l0x_error_state, vl53l0x_bus_timeout_ms, std::forward<TArgs>(transportArgs)...) {
	applyParam(param);
	_next = _param;
	_reconfigure = false;
	_intPending = false;
	_known = false;
	_newData = false;
	_spadInfo = 0;
	_timing = vl53l0x_timing_t();
	_period = 0;
	_phaseStart = _pollAt = _pollStart = 0;
	_polling = false;
	_late = 0;
	memset(_var, 0, sizeof _var);
	_script = vl53l0x_reset_script;
	_step = 0;
	_rmw = 0;
	_dynCount = 0;
	memset(_rx, 0, sizeof _rx);
	memset(_refMap, 0, sizeof _refMap);
	onFail();	// no result yet
}

template <typename TTransport>
void vl53l0x<TTransport>::applyParam(const vl53l0x_param_t &p){
	_param = p;
	if(_param.poll_ms == 0) _param.poll_ms = 2;
	if(_param.signal_limit_kcps > 511990u) _param.signal_limit_kcps = 511990u;	// Pololu's 511.99 MCPS
}

template <typename TTransport>
void vl53l0x<TTransport>::reconfigure(const vl53l0x_param_t &param){
	_next = param;
	_reconfigure = true;
	wake();
}

template <typename TTransport>
uint32_t vl53l0x<TTransport>::nextPollAt() const{
	return _param.use_interrupt ? _phaseStart + _period + _period / 2u : _phaseStart + (_period * 3u) / 4u;
}

template <typename TTransport>
void vl53l0x<TTransport>::dyn(uint8_t kind, uint8_t reg, uint8_t val){
	if(_dynCount < kMaxDyn) _dyn[_dynCount++] = Op{kind, reg, val};	// 43 at most
}

// The parameters, as Pololu's setSignalRateLimit(), setVcselPulsePeriod()
// (pre-range, final range) and setMeasurementTimingBudget() would leave
// the chip, then startContinuous(). Everything is worked out here from
// the copy of the timing registers; the writes are queued.
template <typename TTransport>
void vl53l0x<TTransport>::buildConfig(){
	_dynCount = 0;
	if(_param.signal_limit_kcps != 0){
		_var[vl53l0x_v_signal] = (uint16_t)((_param.signal_limit_kcps * 128u) / 1000u);	// 9.7 MCPS
		dyn(vl53l0x_k_wv16, 0x44, vl53l0x_v_signal);
	}
	// setVcselPulsePeriod(): the period's registers, the timeouts kept in
	// us, the budget kept, then a phase calibration (steps 0x02).
	auto phaseCal = [this](){
		dyn(vl53l0x_k_w, 0x01, 0x02);
		dyn(vl53l0x_k_w, 0x00, 0x01);
		dyn(vl53l0x_k_poll_int, 0x13, 0);
		dyn(vl53l0x_k_w, 0x0B, 0x01);
		dyn(vl53l0x_k_w, 0x00, 0x00);
		dyn(vl53l0x_k_w, 0x01, _timing.seq);
	};
	static const uint8_t prePhaseHigh[4] = {0x18, 0x30, 0x40, 0x50};		// 12, 14, 16, 18
	if(_timing.setPreVcsel(_param.pre_vcsel_pclks)){
		dyn(vl53l0x_k_w, 0x57, prePhaseHigh[(_param.pre_vcsel_pclks - 12) / 2]);	// PRE_RANGE_CONFIG_VALID_PHASE_HIGH
		dyn(vl53l0x_k_w, 0x56, 0x08);										// ..._LOW
		dyn(vl53l0x_k_w, 0x50, _timing.preVcsel);
		_var[vl53l0x_v_new_preto] = _timing.preTimeout;
		dyn(vl53l0x_k_wv16, 0x51, vl53l0x_v_new_preto);
		dyn(vl53l0x_k_w, 0x46, _timing.msrc);
		if(_timing.setBudget(_timing.budgetUs)){
			_var[vl53l0x_v_final_pre] = _timing.finalTimeout;
			dyn(vl53l0x_k_wv16, 0x71, vl53l0x_v_final_pre);
		}
		phaseCal();
	}
	// 8, 10, 12, 14: valid phase high, VCSEL width, phasecal timeout, phasecal limit (page 1)
	static const uint8_t finalRegs[4][4] = {{0x10, 0x02, 0x0C, 0x30}, {0x28, 0x03, 0x09, 0x20},
			{0x38, 0x03, 0x08, 0x20}, {0x48, 0x03, 0x07, 0x20}};
	if(_timing.setFinalVcsel(_param.final_vcsel_pclks)){
		const uint8_t *f = finalRegs[(_param.final_vcsel_pclks - 8) / 2];
		dyn(vl53l0x_k_w, 0x48, f[0]);		// FINAL_RANGE_CONFIG_VALID_PHASE_HIGH
		dyn(vl53l0x_k_w, 0x47, 0x08);		// ..._LOW
		dyn(vl53l0x_k_w, 0x32, f[1]);		// GLOBAL_CONFIG_VCSEL_WIDTH
		dyn(vl53l0x_k_w, 0x30, f[2]);		// ALGO_PHASECAL_CONFIG_TIMEOUT
		dyn(vl53l0x_k_w, 0xFF, 0x01);
		dyn(vl53l0x_k_w, 0x30, f[3]);		// ALGO_PHASECAL_LIM (page 1)
		dyn(vl53l0x_k_w, 0xFF, 0x00);
		dyn(vl53l0x_k_w, 0x70, _timing.finalVcsel);
		_var[vl53l0x_v_final_vcsel] = _timing.finalTimeout;
		dyn(vl53l0x_k_wv16, 0x71, vl53l0x_v_final_vcsel);
		if(_timing.setBudget(_timing.budgetUs)){
			_var[vl53l0x_v_final_final] = _timing.finalTimeout;
			dyn(vl53l0x_k_wv16, 0x71, vl53l0x_v_final_final);
		}
		phaseCal();
	}
	if(_param.timing_budget_us != 0 && _timing.setBudget(_param.timing_budget_us)){
		_var[vl53l0x_v_final_budget] = _timing.finalTimeout;
		dyn(vl53l0x_k_wv16, 0x71, vl53l0x_v_final_budget);
	}
	// startContinuous()
	dyn(vl53l0x_k_w, 0x80, 0x01);
	dyn(vl53l0x_k_w, 0xFF, 0x01);
	dyn(vl53l0x_k_w, 0x00, 0x00);
	dyn(vl53l0x_k_wv8, 0x91, vl53l0x_v_stop);
	dyn(vl53l0x_k_w, 0x00, 0x01);
	dyn(vl53l0x_k_w, 0xFF, 0x00);
	dyn(vl53l0x_k_w, 0x80, 0x00);
	const uint32_t budgetMs = (_timing.budgetUs + 999u) / 1000u;
	if(_param.inter_measurement_ms != 0){
		dyn(vl53l0x_k_rd16, 0xF8, vl53l0x_v_osc);		// OSC_CALIBRATE_VAL
		dyn(vl53l0x_k_hook, 0, vl53l0x_h_im);
		dyn(vl53l0x_k_wv32, 0x04, vl53l0x_v_im);		// SYSTEM_INTERMEASUREMENT_PERIOD
		dyn(vl53l0x_k_w, 0x00, 0x04);					// SYSRANGE_START: timed
		_period = _param.inter_measurement_ms > budgetMs ? _param.inter_measurement_ms : budgetMs;
	} else {
		dyn(vl53l0x_k_w, 0x00, 0x02);					// back to back
		_period = budgetMs;
	}
	dyn(vl53l0x_k_hook, 0, vl53l0x_h_ranging);
}

template <typename TTransport>
void vl53l0x<TTransport>::run(const Op *script, uint32_t nowMs){
	_script = script;
	_step = 0;
	_polling = false;
	enter(vl53l0x_op_state, nowMs);
}

template <typename TTransport>
void vl53l0x<TTransport>::nextStep(uint32_t nowMs){
	++_step;
	_polling = false;
	enter(vl53l0x_op_state, nowMs);
}

template <typename TTransport>
void vl53l0x<TTransport>::hook(uint8_t which, uint32_t nowMs){
	switch(which){
	case vl53l0x_h_id:
		if(_var[vl53l0x_v_id] != VL53L0X_MODEL_ID){
			fail(nowMs);	// didn't come back from the reset
		} else {
			_var[vl53l0x_v_signal] = 32;	// 0.25 MCPS
			run(vl53l0x_init_script, nowMs);
		}
		break;
	case vl53l0x_h_spadmap:{
		// Pololu's: the first `count` SPADs set in the NVM's map, from
		// 12 on if they are aperture SPADs; the rest cleared.
		_spadInfo = (uint8_t)_var[vl53l0x_v_spad];
		const uint8_t count = _spadInfo & 0x7F;
		const uint8_t first = (_spadInfo & 0x80) ? 12 : 0;
		uint8_t enabled = 0;
		for(uint8_t i = 0; i < 48; i++){
			if(i < first || enabled == count){
				_refMap[i / 8] &= (uint8_t)~(1 << (i % 8));
			} else if((_refMap[i / 8] >> (i % 8)) & 0x1){
				enabled++;
			}
		}
		nextStep(nowMs);
		break;
	}
	case vl53l0x_h_init_budget:
		_timing.seq = (uint8_t)_var[vl53l0x_v_seq];
		_timing.msrc = (uint8_t)_var[vl53l0x_v_msrc];
		_timing.preVcsel = (uint8_t)_var[vl53l0x_v_prevcsel];
		_timing.preTimeout = (uint16_t)_var[vl53l0x_v_preto];
		_timing.finalVcsel = (uint8_t)_var[vl53l0x_v_finalvcsel];
		_timing.finalTimeout = (uint16_t)_var[vl53l0x_v_finalto];
		_timing.getBudget();			// with every step (0xFF)
		_timing.seq = 0xE8;
		_timing.setBudget(_timing.budgetUs);	// unchanged if it doesn't fit
		_var[vl53l0x_v_finalto] = _timing.finalTimeout;
		nextStep(nowMs);
		break;
	case vl53l0x_h_init_done:
		buildConfig();
		run(_dyn, nowMs);
		break;
	case vl53l0x_h_im:{
		uint32_t im = _param.inter_measurement_ms;
		const uint16_t osc = (uint16_t)_var[vl53l0x_v_osc];
		if(osc != 0) im *= osc;
		_var[vl53l0x_v_im] = im;
		nextStep(nowMs);
		break;
	}
	case vl53l0x_h_ranging:
		_intPending = false;
		_phaseStart = nowMs;
		_pollAt = nextPollAt();
		enter(vl53l0x_ranging_state, nowMs);
		break;
	default:
		fail(nowMs);
		break;
	}
}

template <typename TTransport>
void vl53l0x<TTransport>::issueStep(uint32_t nowMs){
	const Op &op = _script[_step];
	uint8_t b[4];
	const uint32_t v = op.kind <= vl53l0x_k_wv32 && op.kind != vl53l0x_k_w ? _var[op.val] : 0;
	switch(op.kind){
	case vl53l0x_k_w:
		issued(this->writeReg(op.reg, op.val), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_wv8:
		issued(this->writeReg(op.reg, (uint8_t)v), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_wv16:
		b[0] = (uint8_t)(v >> 8); b[1] = (uint8_t)v;
		issued(this->writeRegs(op.reg, b, 2), vl53l0x_wait_op_state, nowMs);	// copied by the transport
		break;
	case vl53l0x_k_wv32:
		b[0] = (uint8_t)(v >> 24); b[1] = (uint8_t)(v >> 16); b[2] = (uint8_t)(v >> 8); b[3] = (uint8_t)v;
		issued(this->writeRegs(op.reg, b, 4), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_wref:
		issued(this->writeRegs(op.reg, _refMap, 6), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_or_2v8:
		if(!_param.io_2v8){ nextStep(nowMs); break; }
		// fall through
	case vl53l0x_k_or:
	case vl53l0x_k_and:
	case vl53l0x_k_rd:
		issued(this->readRegs(op.reg, _rx, 1), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_rd16:
		issued(this->readRegs(op.reg, _rx, 2), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_rdref:
		issued(this->readRegs(op.reg, _refMap, 6), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_poll_nz:
	case vl53l0x_k_poll_z:
	case vl53l0x_k_poll_int:
		if(!_polling){ _polling = true; _pollStart = nowMs; }
		issued(this->readRegs(op.reg, _rx, 1), vl53l0x_wait_op_state, nowMs);
		break;
	case vl53l0x_k_hook:
		hook(op.val, nowMs);
		break;
	default:
		fail(nowMs);	// can't happen: every script ends in a hook
		break;
	}
}

template <typename TTransport>
void vl53l0x<TTransport>::landStep(uint32_t nowMs){
	const Op &op = _script[_step];
	switch(op.kind){
	case vl53l0x_k_or:
	case vl53l0x_k_or_2v8:
		_rmw = (uint8_t)(_rx[0] | op.val);
		enter(vl53l0x_rmw_write_state, nowMs);
		break;
	case vl53l0x_k_and:
		_rmw = (uint8_t)(_rx[0] & op.val);
		enter(vl53l0x_rmw_write_state, nowMs);
		break;
	case vl53l0x_k_rd:
		_var[op.val] = _rx[0];
		nextStep(nowMs);
		break;
	case vl53l0x_k_rd16:
		_var[op.val] = (uint32_t)((_rx[0] << 8) | _rx[1]);
		nextStep(nowMs);
		break;
	default:
		nextStep(nowMs);
		break;
	}
}

template <typename TTransport>
void vl53l0x<TTransport>::main(uint32_t nowMs){
	switch(_state){
	case vl53l0x_init_state:
		if(_reconfigure){ _reconfigure = false; applyParam(_next); }
		_intPending = false;
		memset(_var, 0, sizeof _var);
		if(this->checkDevice()){
			enter(_known ? vl53l0x_unpage_state : vl53l0x_id_state, nowMs);
		} else {
			fail(nowMs);
		}
		break;
	case vl53l0x_unpage_state:
		issued(this->writeReg(0xFF, 0x00), vl53l0x_wait_unpage_state, nowMs);
		break;
	case vl53l0x_wait_unpage_state:
		if(landed(nowMs)) enter(vl53l0x_id_state, nowMs);
		break;

	// The model ID before anything is written, so a different chip at
	// this address is never reset.
	case vl53l0x_id_state:
		_rx[0] = 0;
		issued(this->readRegs(0xC0, _rx, 1), vl53l0x_wait_id_state, nowMs);
		break;
	case vl53l0x_wait_id_state:
		if(landed(nowMs)){
			if(_rx[0] == VL53L0X_MODEL_ID || (_known && _rx[0] == 0)){
				_known = true;
				run(vl53l0x_reset_script, nowMs);
			} else {
				fail(nowMs);
			}
		}
		break;

	// ---- the scripts ----
	case vl53l0x_op_state:
		issueStep(nowMs);
		break;
	case vl53l0x_wait_op_state:{
		const uint8_t k = _script[_step].kind;
		if(k == vl53l0x_k_poll_nz || k == vl53l0x_k_poll_z || k == vl53l0x_k_poll_int){
			// A failed read while it resets or calibrates is "not yet": only the timeout fails.
			if(!finished(nowMs)) break;
			const bool ok = !this->lastOpFailed();
			const bool done = ok && (k == vl53l0x_k_poll_nz ? _rx[0] != 0 : k == vl53l0x_k_poll_z ? _rx[0] == 0 : (_rx[0] & 0x07) != 0);
			if(done){
				nextStep(nowMs);
			} else if((uint32_t)(nowMs - _pollStart) > vl53l0x_poll_timeout_ms){
				fail(nowMs);
			} else {
				enter(vl53l0x_poll_pause_state, nowMs);
			}
		} else if(landed(nowMs)){
			landStep(nowMs);
		}
		break;
	}
	case vl53l0x_rmw_write_state:
		issued(this->writeReg(_script[_step].reg, _rmw), vl53l0x_wait_rmw_write_state, nowMs);
		break;
	case vl53l0x_wait_rmw_write_state:
		if(landed(nowMs)) nextStep(nowMs);
		break;
	case vl53l0x_poll_pause_state:
		settled(nowMs, vl53l0x_script_poll_ms, vl53l0x_op_state);
		break;

	// ---- ranging ----
	case vl53l0x_ranging_state:
		if(_reconfigure){
			enter(vl53l0x_init_state, nowMs);	// from the reset, which stops it
			break;
		}
		if((uint32_t)(nowMs - _phaseStart) > 2u * _period + vl53l0x_result_margin_ms){
			fail(nowMs);	// stopped ranging
			break;
		}
		if(_intPending || (int32_t)(nowMs - _pollAt) >= 0){
			_intPending = false;
			enter(vl53l0x_ready_state, nowMs);
		} else {
			const uint32_t left = _pollAt - nowMs;
			sleep(left < vl53l0x_request_poll_ms ? left : vl53l0x_request_poll_ms);
		}
		break;
	case vl53l0x_ready_state:
		issued(this->readRegs(0x13, _rx, 1), vl53l0x_wait_ready_state, nowMs);	// RESULT_INTERRUPT_STATUS
		break;
	case vl53l0x_wait_ready_state:
		if(landed(nowMs)){
			if(_rx[0] & 0x07){
				enter(vl53l0x_result_state, nowMs);
			} else {
				// Not yet: again in poll_ms, or at once on onInt(). With the
				// interrupt, a read before the backstop was a stray edge.
				const bool early = _param.use_interrupt && (int32_t)(nowMs - nextPollAt()) < 0;
				_pollAt = early ? nextPollAt() : nowMs + _param.poll_ms;
				enter(vl53l0x_ranging_state, nowMs);
			}
		}
		break;
	case vl53l0x_result_state:
		issued(this->readRegs(0x14, _rx, 12), vl53l0x_wait_result_state, nowMs);	// RESULT_RANGE_STATUS
		break;
	case vl53l0x_wait_result_state:
		if(landed(nowMs)){
			if((uint32_t)(nowMs - _phaseStart) > _period + _period / 2u + _param.poll_ms) ++_late;
			convert(nowMs);
			_newData = true;
			enter(vl53l0x_clear_state, nowMs);
		}
		break;
	case vl53l0x_clear_state:
		issued(this->writeReg(0x0B, 0x01), vl53l0x_wait_clear_state, nowMs);	// SYSTEM_INTERRUPT_CLEAR
		break;
	case vl53l0x_wait_clear_state:
		if(landed(nowMs)){
			_phaseStart = nowMs;
			_pollAt = nextPollAt();
			enter(vl53l0x_ranging_state, nowMs);
		}
		break;

	case vl53l0x_error_state:
		if(errorCleared(nowMs, vl53l0x_error_backoff_ms)){
			enter(vl53l0x_init_state, nowMs);
		}
		break;
	default:
		enter(vl53l0x_init_state, nowMs);
		break;
	}
}

template <typename TTransport>
bool vl53l0x<TTransport>::settled(uint32_t nowMs, uint32_t ms, vl53l0x_state_t next){
	if(elapsed(nowMs, ms)){
		enter(next, nowMs);
		return true;
	}
	sleepRemaining(nowMs, ms);
	return false;
}

// The 12 bytes from 0x14, as ST's GetRangingMeasurementData() reads them:
// status, -, effective SPADs (8.8), -, -, signal (9.7 MCPS), ambient (9.7
// MCPS), range (mm).
template <typename TTransport>
void vl53l0x<TTransport>::convert(uint32_t nowMs){
	const uint8_t *r = _rx;
	auto word = [r](uint8_t i){ return (uint16_t)((r[i] << 8) | r[i + 1]); };
	vl53l0x_result_t out;
	out.device_status = (uint8_t)((r[0] & 0x78) >> 3);
	out.status = vl53l0x_map_status(r[0]);
	out.spads = (uint16_t)(word(2) >> 8);
	out.signal_kcps = ((uint32_t)word(6) * 1000u) >> 7;
	out.ambient_kcps = ((uint32_t)word(8) * 1000u) >> 7;
	out.distance_mm = word(10);
	out.at_ms = nowMs;
	_result = out;
}

template <typename TTransport>
bool vl53l0x<TTransport>::newData(){
	const bool n = _newData;
	_newData = false;
	return n;
}

template <typename TTransport>
bool vl53l0x<TTransport>::GetDistance(uint16_t *mm){
	*mm = _result.distance_mm;
	_newData = false;
	return _result.status == 0;
}

template <typename TTransport>
void vl53l0x<TTransport>::onFail(){
	_result = vl53l0x_result_t();
	_result.status = 255;
}

} /* namespace VL53 */

#endif /* VL53L0X_TPP_ */
