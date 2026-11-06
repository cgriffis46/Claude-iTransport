/*
 * vl53l1x.tpp
 *
 *  vl53l1x's member definitions, ST's default configurations, timing
 *  tables and formulas. vl53l1x.h includes this file at its end, since
 *  templates have to be visible wherever they are used: include
 *  vl53l1x.h, not this file.
 */

#ifndef VL53L1X_TPP_
#define VL53L1X_TPP_

#include <string.h>
#include "../inc/vl53l1x.h"

namespace VL53 {

// ---- ST's tables (stm32duino's VL53L1X and VL53L4CD ULD ports, BSD-3,
// Copyright (c) STMicroelectronics) ----

// VL51L1X_DEFAULT_CONFIGURATION (sic), registers 0x2D..0x87
static const uint8_t vl53l1x_default_config[vl53_config_len] = {
	0x00,0x00,0x00,0x01,0x02,0x00,0x02,0x08,0x00,0x08,0x10,0x01,0x01,0x00,0x00,0x00,
	0x00,0xff,0x00,0x0F,0x00,0x00,0x00,0x00,0x00,0x20,0x0b,0x00,0x00,0x02,0x0a,0x21,
	0x00,0x00,0x05,0x00,0x00,0x00,0x00,0xc8,0x00,0x00,0x38,0xff,0x01,0x00,0x08,0x00,
	0x00,0x01,0xcc,0x0f,0x01,0xf1,0x0d,0x01,0x68,0x00,0x80,0x08,0xb8,0x00,0x00,0x00,
	0x00,0x0f,0x89,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x0f,0x0d,0x0e,0x0e,0x00,
	0x00,0x02,0xc7,0xff,0x9B,0x00,0x00,0x00,0x01,0x00,0x00
};

// VL53L4CD_DEFAULT_CONFIGURATION, registers 0x2D..0x87
static const uint8_t vl53l4cd_default_config[vl53_config_len] = {
	0x12,0x00,0x00,0x11,0x02,0x00,0x02,0x08,0x00,0x08,0x10,0x01,0x01,0x00,0x00,0x00,
	0x00,0xff,0x00,0x0F,0x00,0x00,0x00,0x00,0x00,0x20,0x0b,0x00,0x00,0x02,0x14,0x21,
	0x00,0x00,0x05,0x00,0x00,0x00,0x00,0xc8,0x00,0x00,0x38,0xff,0x01,0x00,0x08,0x00,
	0x00,0x01,0xcc,0x07,0x01,0xf1,0x05,0x00,0xa0,0x00,0x80,0x08,0x38,0x00,0x00,0x00,
	0x00,0x0f,0x89,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x01,0x07,0x05,0x06,0x06,0x00,
	0x00,0x02,0xc7,0xff,0x9B,0x00,0x00,0x00,0x01,0x00,0x00
};

// GetRangeStatus() (L1X) and GetResult()'s status_rtn (L4CD): the same map,
// except that the L4CD passes 24..31 through unchanged and the L1X makes them 255.
inline uint8_t vl53_map_status(uint8_t raw, bool l4cd){
	static const uint8_t map[24] = {255, 255, 255, 5, 2, 4, 1, 7, 3, 0, 255, 255, 9, 13,
			255, 255, 255, 255, 10, 6, 255, 255, 11, 12};
	raw &= 0x1F;
	return raw < 24 ? map[raw] : (l4cd ? raw : 255);
}

inline const char* vl53_status_text(uint8_t s){
	switch(s){
	case 0: return "valid";
	case 1: return "sigma above threshold";
	case 2: return "signal below threshold";
	case 3: return "below minimum range";
	case 4: return "phase out of limits";
	case 5: return "hardware failure";
	case 6: return "no wrap-around check";
	case 7: return "wrapped target";
	case 8: return "processing failure";
	case 9: return "crosstalk failure";
	case 10: return "interrupt error";
	case 11: return "merged target";
	case 12: return "signal too low";
	case 13: return "status 13";
	default: return "no result";
	}
}

// SetTimingBudgetInMs()'s tables
inline bool vl53l1x_budget_regs(vl53l1x_distance_mode_t dm, uint16_t budgetMs, uint16_t *a, uint16_t *b){
	struct Row{ uint16_t ms, a, b; };
	static const Row shortRows[] = {{15, 0x001D, 0x0027}, {20, 0x0051, 0x006E}, {33, 0x00D6, 0x006E},
			{50, 0x01AE, 0x01E8}, {100, 0x02E1, 0x0388}, {200, 0x03E1, 0x0496}, {500, 0x0591, 0x05C1}};
	static const Row longRows[] = {{20, 0x001E, 0x0022}, {33, 0x0060, 0x006E}, {50, 0x00AD, 0x00C6},
			{100, 0x01CC, 0x01EA}, {200, 0x02D9, 0x02F8}, {500, 0x048F, 0x04A4}};
	const Row *rows = dm == vl53_mode_short ? shortRows : longRows;
	const unsigned n = dm == vl53_mode_short ? 7 : 6;
	for(unsigned i = 0; i < n; ++i){
		if(rows[i].ms == budgetMs){ *a = rows[i].a; *b = rows[i].b; return true; }
	}
	return false;
}

// SetInterMeasurementInMs(): (uint32_t)(ClockPLL * InterMeasMs * 1.075), in double
inline uint32_t vl53l1x_im_reg(uint16_t clockPll, uint32_t imMs){
	const uint16_t pll = (uint16_t)(clockPll & 0x3FF);
	return (uint32_t)((double)((uint32_t)pll * imMs) * 1.075);
}

// SetRangeTiming() (L4CD), expression for expression, float included.
inline void vl53l4cd_timing_regs(uint16_t oscFreq, uint16_t clockPll, uint32_t budgetMs, uint32_t imMs,
		uint32_t *im, uint16_t *a, uint16_t *b){
	uint32_t macroPeriodUs = 0, budgetUs = 0;
	if(oscFreq != 0){
		budgetUs = budgetMs * 1000u;
		macroPeriodUs = (uint32_t)(2304u * (0x40000000u / (uint32_t)oscFreq)) >> 6;
	}
	if(imMs == 0){
		*im = 0;
		budgetUs -= 2500u;
	} else {
		float factor = 1.055f;
		factor = factor * (float)imMs * (float)(uint16_t)(clockPll & 0x3FF);
		*im = (uint32_t)factor;
		budgetUs -= 4300u;
		budgetUs /= 2u;
	}
	const uint32_t scaled = budgetUs << 12;
	const uint32_t mul[2] = {16u, 12u};
	uint16_t *out[2] = {a, b};
	for(int k = 0; k < 2; ++k){
		uint16_t msByte = 0;
		const uint32_t tmp = macroPeriodUs * mul[k];
		const uint32_t d = tmp >> 6;
		uint32_t lsByte = d == 0 ? 0 : ((scaled + (d >> 1)) / d) - 1u;
		while((lsByte & 0xFFFFFF00u) > 0u){
			lsByte >>= 1;
			msByte++;
		}
		*out[k] = (uint16_t)((uint16_t)(msByte << 8) + (uint16_t)(lsByte & 0xFFu));
	}
}

// ---- the driver ----

template <typename TTransport>
template <typename... TArgs>
vl53l1x<TTransport>::vl53l1x(const vl53l1x_param_t &param, TArgs&&... transportArgs)
	: base(vl53_init_state, vl53_error_state, vl53_bus_timeout_ms, std::forward<TArgs>(transportArgs)...) {
	_next = param;
	_req = param;
	_reconfigure = false;
	_intPending = false;
	_chip = vl53_chip_any;
	_newData = false;
	_dropNext = false;
	_starting = false;
	_intActive = 1;
	_budget = 0;
	_period = 0;
	_phaseStart = 0;
	_late = 0;
	_pollAt = 0;
	_calStep = 0;
	_oscFreq = 0;
	_clockPll = 0;
	_opticalCentre = 0;
	_opCount = _opNext = 0;
	_afterOps = vl53_init_state;
	memset(_tx, 0, sizeof _tx);
	memset(_rx, 0, sizeof _rx);
	memset(_config, 0, sizeof _config);
	applyParam(param);
	onFail();	// no result yet
}

// Holds the parameters to what the chip takes.
// Always from what was asked (_req), so the limits of the chip found are
// the ones applied.
template <typename TTransport>
void vl53l1x<TTransport>::applyParam(const vl53l1x_param_t &p){
	const bool started = _chip != vl53_chip_any;
	const vl53l1x_chip_t keep = _req.chip;
	_req = p;
	if(started) _req.chip = keep;	// reconfigure() doesn't change the chip
	_param = _req;
	if(_param.poll_ms == 0) _param.poll_ms = 2;
	if(_param.roi_x != 0 || _param.roi_y != 0){
		if(_param.roi_x < 4) _param.roi_x = 4;
		if(_param.roi_y < 4) _param.roi_y = 4;
		if(_param.roi_x > 16) _param.roi_x = 16;
		if(_param.roi_y > 16) _param.roi_y = 16;
	}
	const vl53l1x_chip_t c = started ? _chip : _param.chip;
	if(c == vl53_chip_l4cd){
		uint16_t tb = _param.timing_budget_ms;
		if(tb < 10) tb = 10;
		if(tb > 200) tb = 200;
		_budget = tb;
		if(_param.inter_measurement_ms != 0 && _param.inter_measurement_ms <= tb) _param.inter_measurement_ms = tb + 1u;
	} else {
		// The L1X's table: the next budget up from what was asked.
		static const uint16_t steps[] = {15, 20, 33, 50, 100, 200, 500};
		uint16_t tb = 500;
		for(unsigned i = 0; i < 7; ++i){
			if(steps[i] == 15 && _param.distance_mode != vl53_mode_short) continue;
			if(steps[i] >= _param.timing_budget_ms){ tb = steps[i]; break; }
		}
		_budget = tb;
		if(_param.inter_measurement_ms < tb) _param.inter_measurement_ms = tb;
		if(_param.inter_measurement_ms > 65535u) _param.inter_measurement_ms = 65535u;
	}
	_period = (c == vl53_chip_l4cd && _param.inter_measurement_ms == 0) ? _budget : _param.inter_measurement_ms;
}

template <typename TTransport>
uint32_t vl53l1x<TTransport>::periodMs() const{
	return _period;
}

template <typename TTransport>
void vl53l1x<TTransport>::reconfigure(const vl53l1x_param_t &param){
	_next = param;
	_reconfigure = true;
	wake();
}

// ---- the queued writes: each one transfer (index + data), in order ----

template <typename TTransport>
void vl53l1x<TTransport>::queue(uint16_t reg, uint8_t len, uint32_t value){
	if(_opCount >= kMaxOps) return;	// can't happen: the most queued is 15
	_ops[_opCount++] = Op{reg, len, nullptr, value};
}

template <typename TTransport>
void vl53l1x<TTransport>::queueBlock(uint16_t reg, uint8_t len, const uint8_t *src){
	if(_opCount >= kMaxOps) return;
	_ops[_opCount++] = Op{reg, len, src, 0};
}

template <typename TTransport>
void vl53l1x<TTransport>::runOps(vl53l1x_state_t after, uint32_t nowMs){
	_opNext = 0;
	_afterOps = after;
	enter(_opCount ? vl53_op_state : after, nowMs);
}

// SensorInit(): the default configuration (one write per 30 bytes, where
// ST writes a byte at a time), then ranging started for the VHV.
template <typename TTransport>
void vl53l1x<TTransport>::queueInit(){
	memcpy(_config, _chip == vl53_chip_l4cd ? vl53l4cd_default_config : vl53l1x_default_config, vl53_config_len);
	if(_param.io_2v8){
		_config[vl53_reg_pad_i2c - vl53_reg_config_start] |= 0x01;
		_config[vl53_reg_pad_gpio - vl53_reg_config_start] |= 0x01;
	}
	// GPIO1's polarity, as CheckForDataReady() works it out: bit 4 set is active low.
	_intActive = (_config[vl53_reg_gpio_mux - vl53_reg_config_start] & 0x10) ? 0 : 1;
	clearOps();
	const uint8_t piece = ISensorTransport::kMaxWriteLen - 2;
	for(uint8_t off = 0; off < vl53_config_len; off += piece){
		const uint8_t n = (uint8_t)((vl53_config_len - off) < piece ? (vl53_config_len - off) : piece);
		queueBlock((uint16_t)(vl53_reg_config_start + off), n, &_config[off]);
	}
	queue(vl53_reg_mode_start, 1, 0x40);
}

// The rest of SensorInit(), after the VHV ranging's data-ready.
template <typename TTransport>
void vl53l1x<TTransport>::queueInitTail(){
	clearOps();
	queue(vl53_reg_interrupt_clear, 1, 0x01);
	queue(vl53_reg_mode_start, 1, 0x00);
	queue(vl53_reg_vhv_loop_bound, 1, 0x09);	// two bounds VHV
	queue(vl53_reg_vhv_init, 1, 0x00);			// start VHV from the previous temperature
	if(_chip == vl53_chip_l4cd) queue(vl53_reg_l4cd_0x24, 2, 0x0500);
}

// The parameters, as ST's Set...() calls write them, and the start.
template <typename TTransport>
void vl53l1x<TTransport>::queueConfig(){
	clearOps();
	const bool l4cd = _chip == vl53_chip_l4cd;
	uint32_t imReg = 0;
	if(l4cd){
		uint16_t a, b;
		vl53l4cd_timing_regs(_oscFreq, _clockPll, _budget, _param.inter_measurement_ms, &imReg, &a, &b);
		// StartRanging() goes by the register: 0 (asked for, or a PLL
		// whose low 10 bits are 0) ranges back to back.
		if(imReg == 0) _period = _budget;
		queue(vl53_reg_intermeasurement, 4, imReg);
		queue(vl53_reg_timeout_a, 2, a);
		queue(vl53_reg_timeout_b, 2, b);
	} else {
		if(_param.distance_mode == vl53_mode_short){
			queue(vl53_reg_phasecal_timeout, 1, 0x14);
			queue(vl53_reg_vcsel_a, 1, 0x07);
			queue(vl53_reg_vcsel_b, 1, 0x05);
			queue(vl53_reg_valid_phase_high, 1, 0x38);
			queue(vl53_reg_woi_sd0, 2, 0x0705);
			queue(vl53_reg_initial_phase_sd0, 2, 0x0606);
		} else {
			queue(vl53_reg_phasecal_timeout, 1, 0x0A);
			queue(vl53_reg_vcsel_a, 1, 0x0F);
			queue(vl53_reg_vcsel_b, 1, 0x0D);
			queue(vl53_reg_valid_phase_high, 1, 0xB8);
			queue(vl53_reg_woi_sd0, 2, 0x0F0D);
			queue(vl53_reg_initial_phase_sd0, 2, 0x0E0E);
		}
		uint16_t a = 0, b = 0;
		vl53l1x_budget_regs(_param.distance_mode, _budget, &a, &b);	// _budget is from the table
		queue(vl53_reg_timeout_a, 2, a);
		queue(vl53_reg_timeout_b, 2, b);
		queue(vl53_reg_intermeasurement, 4, vl53l1x_im_reg(_clockPll, _param.inter_measurement_ms));
		if(_param.roi_x != 0){
			// SetROI(): the chip's optical centre unless either side is over 10
			const uint8_t centre = (_param.roi_x > 10 || _param.roi_y > 10) ? 199 : _opticalCentre;
			queue(vl53_reg_roi_centre, 1, centre);
			queue(vl53_reg_roi_size, 1, (uint8_t)(((_param.roi_y - 1) << 4) | (_param.roi_x - 1)));
		}
	}
	if(_param.set_offset){
		queue(vl53_reg_part_to_part_offset, 2, (uint16_t)((uint16_t)_param.offset_mm * 4u));
		queue(vl53_reg_part_to_part_offset + 2, 2, 0);	// inner
		queue(vl53_reg_part_to_part_offset + 4, 2, 0);	// outer
	}
	if(_param.set_xtalk){
		queue(vl53_reg_xtalk_plane_offset + 2, 2, 0);	// X gradient
		queue(vl53_reg_xtalk_plane_offset + 4, 2, 0);	// Y gradient
		queue(vl53_reg_xtalk_plane_offset, 2, (uint16_t)(((uint32_t)_param.xtalk_cps << 9) / 1000u));
	}
	if(_param.signal_threshold_kcps != 0) queue(vl53_reg_min_count_rate, 2, (uint16_t)(_param.signal_threshold_kcps >> 3));
	if(_param.sigma_threshold_mm != 0 && _param.sigma_threshold_mm <= (0xFFFF >> 2))
		queue(vl53_reg_sigma_thresh, 2, (uint16_t)(_param.sigma_threshold_mm << 2));
	// StartRanging(): the L4CD ranges back to back (0x21) with no inter-measurement period
	queue(vl53_reg_mode_start, 1, (l4cd && imReg == 0) ? 0x21 : 0x40);
	_dropNext = l4cd;
	_starting = true;
}

// The index alone, before a read.
template <typename TTransport>
bool vl53l1x<TTransport>::sendIndex(uint16_t reg){
	_tx[0] = (uint8_t)(reg >> 8);
	_tx[1] = (uint8_t)reg;
	return this->writeBytes(_tx, 2);
}

template <typename TTransport>
uint32_t vl53l1x<TTransport>::nextPollAt() const{
	// From the last result: a backstop a period and a half on with the
	// interrupt, three quarters of a period without.
	return _param.use_interrupt ? _phaseStart + _period + _period / 2u : _phaseStart + (_period * 3u) / 4u;
}

template <typename TTransport>
void vl53l1x<TTransport>::main(uint32_t nowMs){
	switch(_state){
	case vl53_init_state:
		_chip = vl53_chip_any;
		_intPending = false;
		_starting = false;
		if(_reconfigure){ _reconfigure = false; applyParam(_next); }
		if(this->checkDevice()){
			enter(vl53_reset_lo_state, nowMs);
		} else {
			fail(nowMs);
		}
		break;

	// ---- soft reset and boot ----
	case vl53_reset_lo_state:
		_tx[0] = 0x00; _tx[1] = 0x00; _tx[2] = 0x00;
		issued(this->writeBytes(_tx, 3), vl53_wait_reset_lo_state, nowMs);
		break;
	case vl53_wait_reset_lo_state:
		if(landed(nowMs)) enter(vl53_reset_pause_state, nowMs);
		break;
	case vl53_reset_pause_state:
		settled(nowMs, vl53_reset_hold_ms, vl53_reset_hi_state);
		break;
	case vl53_reset_hi_state:
		_tx[0] = 0x00; _tx[1] = 0x00; _tx[2] = 0x01;
		issued(this->writeBytes(_tx, 3), vl53_wait_reset_hi_state, nowMs);
		break;
	case vl53_wait_reset_hi_state:
		if(landed(nowMs)){
			_phaseStart = nowMs;
			enter(vl53_boot_index_state, nowMs);
		}
		break;
	// While the firmware boots the chip may NACK: only the timeout fails.
	case vl53_boot_index_state:
		issued(sendIndex(vl53_reg_system_status), vl53_wait_boot_index_state, nowMs);
		break;
	case vl53_wait_boot_index_state:
		if(finished(nowMs)){
			enter(this->lastOpFailed() ? vl53_boot_pause_state : vl53_boot_read_state, nowMs);
		}
		break;
	case vl53_boot_read_state:
		_rx[0] = 0;
		issued(this->readBytes(_rx, 1), vl53_wait_boot_read_state, nowMs);
		break;
	case vl53_wait_boot_read_state:
		if(finished(nowMs)){
			if(!this->lastOpFailed() && (_rx[0] & 0x01)){
				enter(vl53_id_index_state, nowMs);
			} else {
				enter(vl53_boot_pause_state, nowMs);
			}
		}
		break;
	case vl53_boot_pause_state:
		if((uint32_t)(nowMs - _phaseStart) > vl53_boot_timeout_ms){
			fail(nowMs);	// never booted
		} else {
			settled(nowMs, vl53_boot_poll_ms, vl53_boot_index_state);
		}
		break;

	// ---- which chip ----
	case vl53_id_index_state:
		issued(sendIndex(vl53_reg_model_id), vl53_wait_id_index_state, nowMs);
		break;
	case vl53_wait_id_index_state:
		if(landed(nowMs)) enter(vl53_id_read_state, nowMs);
		break;
	case vl53_id_read_state:
		_rx[0] = _rx[1] = 0;
		issued(this->readBytes(_rx, 2), vl53_wait_id_read_state, nowMs);
		break;
	case vl53_wait_id_read_state:
		if(landed(nowMs)){
			const uint16_t id = (uint16_t)((_rx[0] << 8) | _rx[1]);
			vl53l1x_chip_t c = vl53_chip_any;
			if(id == VL53L1X_MODEL_ID) c = vl53_chip_l1x;
			if(id == VL53L4CD_MODEL_ID) c = vl53_chip_l4cd;
			if(c == vl53_chip_any || (_param.chip != vl53_chip_any && _param.chip != c)){
				fail(nowMs);	// not one of these, or not the one asked for
				break;
			}
			_chip = c;
			applyParam(_req);	// the limits are the chip's
			queueInit();
			runOps(vl53_vhv_index_state, nowMs);
			_phaseStart = nowMs;
		}
		break;

	// ---- queued writes ----
	case vl53_op_state:{
		const Op &op = _ops[_opNext];
		_tx[0] = (uint8_t)(op.reg >> 8);
		_tx[1] = (uint8_t)op.reg;
		if(op.src){
			memcpy(&_tx[2], op.src, op.len);
		} else {
			for(uint8_t i = 0; i < op.len; ++i) _tx[2 + i] = (uint8_t)(op.value >> (8 * (op.len - 1 - i)));	// big-endian
		}
		issued(this->writeBytes(_tx, (uint8_t)(op.len + 2)), vl53_wait_op_state, nowMs);
		break;
	}
	case vl53_wait_op_state:
		if(landed(nowMs)){
			if(++_opNext < _opCount){
				enter(vl53_op_state, nowMs);
			} else {
				if(_afterOps == vl53_vhv_index_state) _phaseStart = nowMs;
				if(_starting){
					// ranging (re)started: the period runs from now
					_starting = false;
					_intPending = false;	// from SensorInit()'s ranging, or the last before a stop
					_phaseStart = nowMs;
					_pollAt = nextPollAt();
				}
				enter(_afterOps, nowMs);
			}
		}
		break;

	// ---- SensorInit()'s ranging: wait for its data ----
	case vl53_vhv_index_state:
		issued(sendIndex(vl53_reg_gpio_status), vl53_wait_vhv_index_state, nowMs);
		break;
	case vl53_wait_vhv_index_state:
		if(landed(nowMs)) enter(vl53_vhv_read_state, nowMs);
		break;
	case vl53_vhv_read_state:
		issued(this->readBytes(_rx, 1), vl53_wait_vhv_read_state, nowMs);
		break;
	case vl53_wait_vhv_read_state:
		if(landed(nowMs)){
			if((_rx[0] & 0x01) == _intActive){
				queueInitTail();
				_calStep = 0;
				runOps(vl53_cal_index_state, nowMs);
			} else {
				enter(vl53_vhv_pause_state, nowMs);
			}
		}
		break;
	case vl53_vhv_pause_state:
		if((uint32_t)(nowMs - _phaseStart) > vl53_boot_timeout_ms){
			fail(nowMs);	// SensorInit()'s ranging never finished
		} else {
			settled(nowMs, vl53_boot_poll_ms, vl53_vhv_index_state);
		}
		break;

	// ---- what the parameters need from the chip: the L4CD's oscillator
	// (0x0006), the PLL (0x00DE), the L1X's optical centre (0x013E) ----
	case vl53_cal_index_state:{
		const uint16_t regs[3] = {vl53_reg_osc_frequency, vl53_reg_osc_calibrate, vl53_reg_optical_centre};
		if(_calStep == 0 && _chip != vl53_chip_l4cd) _calStep = 1;
		if(_calStep == 2 && _chip != vl53_chip_l1x) _calStep = 3;
		if(_calStep >= 3){
			queueConfig();
			runOps(vl53_ranging_state, nowMs);
			break;
		}
		issued(sendIndex(regs[_calStep]), vl53_wait_cal_index_state, nowMs);
		break;
	}
	case vl53_wait_cal_index_state:
		if(landed(nowMs)) enter(vl53_cal_read_state, nowMs);
		break;
	case vl53_cal_read_state:
		issued(this->readBytes(_rx, _calStep == 2 ? 1 : 2), vl53_wait_cal_read_state, nowMs);
		break;
	case vl53_wait_cal_read_state:
		if(landed(nowMs)){
			const uint16_t w = (uint16_t)((_rx[0] << 8) | _rx[1]);
			if(_calStep == 0) _oscFreq = w;
			if(_calStep == 1) _clockPll = w;
			if(_calStep == 2) _opticalCentre = _rx[0];
			if(_calStep == 0 && _oscFreq == 0){
				fail(nowMs);	// SetRangeTiming() refuses it
				break;
			}
			++_calStep;
			enter(vl53_cal_index_state, nowMs);
		}
		break;

	// ---- ranging ----
	case vl53_ranging_state:
		if(_reconfigure){
			_reconfigure = false;
			applyParam(_next);
			_newData = false;
			clearOps();
			queue(vl53_reg_mode_start, 1, 0x00);		// StopRanging()
			queue(vl53_reg_interrupt_clear, 1, 0x01);
			_calStep = 1;	// the PLL again; the oscillator and centre don't change
			runOps(vl53_cal_index_state, nowMs);
			break;
		}
		if((uint32_t)(nowMs - _phaseStart) > 2u * _period + vl53_result_margin_ms){
			fail(nowMs);	// stopped ranging
			break;
		}
		if(_intPending || (int32_t)(nowMs - _pollAt) >= 0){
			_intPending = false;
			enter(vl53_ready_index_state, nowMs);
		} else {
			const uint32_t left = _pollAt - nowMs;
			sleep(left < vl53_request_poll_ms ? left : vl53_request_poll_ms);
		}
		break;
	case vl53_ready_index_state:
		issued(sendIndex(vl53_reg_gpio_status), vl53_wait_ready_index_state, nowMs);
		break;
	case vl53_wait_ready_index_state:
		if(landed(nowMs)) enter(vl53_ready_read_state, nowMs);
		break;
	case vl53_ready_read_state:
		issued(this->readBytes(_rx, 1), vl53_wait_ready_read_state, nowMs);
		break;
	case vl53_wait_ready_read_state:
		if(landed(nowMs)){
			if((_rx[0] & 0x01) == _intActive){
				enter(vl53_result_index_state, nowMs);
			} else {
				// Not yet: again in poll_ms, or at once on onInt(). With the
				// interrupt, a read before the backstop was a stray edge:
				// back to waiting for it.
				const bool early = _param.use_interrupt && (int32_t)(nowMs - nextPollAt()) < 0;
				_pollAt = early ? nextPollAt() : nowMs + _param.poll_ms;
				enter(vl53_ranging_state, nowMs);
			}
		}
		break;
	case vl53_result_index_state:
		issued(sendIndex(vl53_reg_result), vl53_wait_result_index_state, nowMs);
		break;
	case vl53_wait_result_index_state:
		if(landed(nowMs)) enter(vl53_result_read_state, nowMs);
		break;
	case vl53_result_read_state:
		issued(this->readBytes(_rx, vl53_result_len), vl53_wait_result_read_state, nowMs);
		break;
	case vl53_wait_result_read_state:
		if(landed(nowMs)){
			if((uint32_t)(nowMs - _phaseStart) > _period + _period / 2u + _param.poll_ms) ++_late;
			_phaseStart = nowMs;
			_pollAt = nextPollAt();
			if(_dropNext){
				_dropNext = false;
			} else {
				convert(nowMs);
				_newData = true;
			}
			clearOps();
			queue(vl53_reg_interrupt_clear, 1, 0x01);	// ClearInterrupt()
			runOps(vl53_ranging_state, nowMs);
		}
		break;

	case vl53_error_state:
		if(errorCleared(nowMs, vl53_error_backoff_ms)){
			enter(vl53_init_state, nowMs);
		}
		break;
	default:
		enter(vl53_init_state, nowMs);
		break;
	}
}

// A pause: true (and on to next) once ms have passed in this state;
// otherwise sleeps for what is left.
template <typename TTransport>
bool vl53l1x<TTransport>::settled(uint32_t nowMs, uint32_t ms, vl53l1x_state_t next){
	if(elapsed(nowMs, ms)){
		enter(next, nowMs);
		return true;
	}
	sleepRemaining(nowMs, ms);
	return false;
}

// The 17 bytes from 0x0089: status, -, -, SPADs (8.8), L4CD signal
// (0x8E), ambient (0x90), sigma (0x92, 14.2), phase (0x94), distance
// (0x96), L1X signal (0x98, crosstalk corrected). Rates are kcps / 8.
template <typename TTransport>
void vl53l1x<TTransport>::convert(uint32_t nowMs){
	const uint8_t *r = _rx;
	auto word = [r](uint8_t i){ return (uint16_t)((r[i] << 8) | r[i + 1]); };
	vl53l1x_result_t out;
	out.status = vl53_map_status(r[0], _chip == vl53_chip_l4cd);
	out.spads = (uint16_t)(word(3) >> 8);
	out.signal_kcps = (uint32_t)word(_chip == vl53_chip_l4cd ? 5 : 15) * 8u;
	out.ambient_kcps = (uint32_t)word(7) * 8u;
	out.sigma_mm = (uint16_t)(word(9) / 4u);
	out.distance_mm = word(13);
	out.at_ms = nowMs;
	if(out.spads == 0) out.status = 255;	// the L4CD's GetResult(): nothing measured
	_result = out;
}

template <typename TTransport>
bool vl53l1x<TTransport>::newData(){
	const bool n = _newData;
	_newData = false;
	return n;
}

template <typename TTransport>
bool vl53l1x<TTransport>::GetDistance(uint16_t *mm){
	*mm = _result.distance_mm;
	_newData = false;
	return _result.status == 0;
}

template <typename TTransport>
void vl53l1x<TTransport>::onFail(){
	_result = vl53l1x_result_t();
	_result.status = 255;
}

} /* namespace VL53 */

#endif /* VL53L1X_TPP_ */
