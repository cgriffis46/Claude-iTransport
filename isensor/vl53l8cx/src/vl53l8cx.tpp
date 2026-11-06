/*
 * vl53l8cx.tpp
 *
 *  vl53l8cx's member definitions and its start-up script. vl53l8cx.h
 *  includes this file at its end: include vl53l8cx.h, not this file.
 *
 *  Everything here follows ST's ULD 1.3.0 (vl53l8cx_api.c, stm32duino's
 *  VL53L8CX library 2.1.0, BSD-3, Copyright (c) 2021 STMicroelectronics):
 *  the register writes, polls, DCI commands and data layouts are its, in
 *  its order.
 */

#ifndef VL53L8CX_TPP_
#define VL53L8CX_TPP_

#include "../inc/vl53l8cx.h"

namespace VL53 {

// ---- ST's DCI indices and block headers (vl53l8cx_api.h) ----

const uint16_t vl53l8cx_dci_zone_config = 0x5450;
const uint16_t vl53l8cx_dci_freq_hz = 0x5458;
const uint16_t vl53l8cx_dci_int_time = 0x545C;
const uint16_t vl53l8cx_dci_fw_nb_target = 0x5478;
const uint16_t vl53l8cx_dci_ranging_mode = 0xAD30;
const uint16_t vl53l8cx_dci_dss_config = 0xAD38;
const uint16_t vl53l8cx_dci_target_order = 0xAE64;
const uint16_t vl53l8cx_dci_sharpener = 0xAED8;
const uint16_t vl53l8cx_dci_single_range = 0xD964;
const uint16_t vl53l8cx_dci_output_config = 0xD968;
const uint16_t vl53l8cx_dci_output_enables = 0xD970;
const uint16_t vl53l8cx_dci_output_list = 0xD980;
const uint16_t vl53l8cx_dci_pipe_control = 0xDB80;
const uint16_t vl53l8cx_dci_ui_range = 0x5440;		// start_ranging() reads the frame size here
const uint16_t vl53l8cx_dci_laser = 0xE0C4;		// and the laser safety flag here
const uint16_t vl53l8cx_ui_cmd_status = 0x2C00;
const uint16_t vl53l8cx_ui_cmd_start = 0x2C04;
const uint16_t vl53l8cx_ui_cmd_end = 0x2FFF;

// Output block headers: start, metadata, common data, ambient, SPADs,
// targets detected, signal, sigma, distance, reflectance, status, motion.
// One set for one target per zone, another for more (ST's #if).
static const uint32_t vl53l8cx_bh_one[12] = {0x0000000Du, 0x54B400C0u, 0x54C00040u, 0x54D00104u, 0x55D00404u,
	0xDB840401u, 0xDBC40404u, 0xDEC40402u, 0xDF440402u, 0xE0440401u, 0xE0840401u, 0xD85808C0u};
static const uint32_t vl53l8cx_bh_multi[12] = {0x0000000Du, 0x54B400C0u, 0x54C00040u, 0x54D00104u, 0x55D00404u,
	0x57D00401u, 0x58900404u, 0x64900402u, 0x66900402u, 0x6A900401u, 0x6B900401u, 0xCC5008C0u};
// Every output but the motion indicator (bit 11): 7 + 8 + 16 + ... + 1024
const uint32_t vl53l8cx_output_enables0 = 0x7FFu;

// ST's SwapBuffer(): each four bytes reversed (the firmware's words are
// big-endian; ST's host order little-endian).
static inline void vl53l8cx_swap(uint8_t *b, uint32_t size){
	for(uint32_t i = 0; i + 3 < size; i += 4){
		uint8_t t = b[i]; b[i] = b[i + 3]; b[i + 3] = t;
		t = b[i + 1]; b[i + 1] = b[i + 2]; b[i + 2] = t;
	}
}
static inline uint32_t vl53l8cx_le32(const uint8_t *b){
	return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static inline void vl53l8cx_put_le32(uint8_t *b, uint32_t v){
	b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
}

// ---- vl53l8cx_init(), up to the firmware's checksum ----

#define VL8_W(r, v)            {vl53l8cx_k_w8, (uint8_t)(v), 0, 0, (uint16_t)(r), 0}
#define VL8_RD(r, n)           {vl53l8cx_k_rd, 0, 0, 0, (uint16_t)(r), (uint16_t)(n)}
#define VL8_WB(r, s, n)        {vl53l8cx_k_wblk, (uint8_t)(s), 0, 0, (uint16_t)(r), (uint16_t)(n)}
#define VL8_POLL(r, n, p, m, e) {vl53l8cx_k_poll, (uint8_t)(p), (uint8_t)(m), (uint8_t)(e), (uint16_t)(r), (uint16_t)(n)}
#define VL8_WAIT(ms)           {vl53l8cx_k_wait, 0, 0, 0, 0, (uint16_t)(ms)}
#define VL8_HOOK(h)            {vl53l8cx_k_hook, (uint8_t)(h), 0, 0, 0, 0}

static const vl53l8cx_op_t vl53l8cx_init_script[] = {
	// SW reboot sequence
	VL8_W(0x7FFF, 0x00), VL8_W(0x0009, 0x04), VL8_W(0x000F, 0x40), VL8_W(0x000A, 0x03),
	VL8_RD(0x7FFF, 1), VL8_W(0x000C, 0x01),
	VL8_W(0x0101, 0x00), VL8_W(0x0102, 0x00), VL8_W(0x010A, 0x01), VL8_W(0x4002, 0x01),
	VL8_W(0x4002, 0x00), VL8_W(0x010A, 0x03), VL8_W(0x0103, 0x01), VL8_W(0x000C, 0x00),
	VL8_W(0x000F, 0x43), VL8_WAIT(1), VL8_W(0x000F, 0x40), VL8_W(0x000A, 0x01), VL8_WAIT(100),
	// Wait for the sensor to boot
	VL8_W(0x7FFF, 0x00), VL8_POLL(0x0006, 1, 0, 0xFF, 1),
	VL8_W(0x000E, 0x01), VL8_W(0x7FFF, 0x02),
	// Enable FW access
	VL8_W(0x7FFF, 0x01), VL8_W(0x0006, 0x01), VL8_POLL(0x0021, 1, 0, 0xFF, 0x04),
	VL8_W(0x7FFF, 0x00),
	// Enable host access to GO1
	VL8_RD(0x7FFF, 1), VL8_W(0x000C, 0x01),
	// Power ON status
	VL8_W(0x7FFF, 0x00), VL8_W(0x0101, 0x00), VL8_W(0x0102, 0x00), VL8_W(0x010A, 0x01),
	VL8_W(0x4002, 0x01), VL8_W(0x4002, 0x00), VL8_W(0x010A, 0x03), VL8_W(0x0103, 0x01),
	VL8_W(0x400F, 0x00), VL8_W(0x021A, 0x43), VL8_W(0x021A, 0x03), VL8_W(0x021A, 0x01),
	VL8_W(0x021A, 0x00), VL8_W(0x0219, 0x00), VL8_W(0x021B, 0x00),
	// Wake up MCU
	VL8_W(0x7FFF, 0x00), VL8_RD(0x7FFF, 1), VL8_W(0x7FFF, 0x01),
	// Download FW into the VL53L8CX
	VL8_W(0x7FFF, 0x09), VL8_WB(0x0000, vl53l8cx_src_fw0, 0x8000),
	VL8_W(0x7FFF, 0x0A), VL8_WB(0x0000, vl53l8cx_src_fw1, 0x8000),
	VL8_W(0x7FFF, 0x0B), VL8_WB(0x0000, vl53l8cx_src_fw2, 0x5000),
	VL8_W(0x7FFF, 0x01),
	// Check if FW correctly downloaded
	VL8_W(0x7FFF, 0x01), VL8_W(0x0006, 0x03), VL8_WAIT(5),
	VL8_W(0x7FFF, 0x00), VL8_RD(0x7FFF, 1), VL8_W(0x000C, 0x01),
	// Reset MCU and wait boot
	VL8_W(0x7FFF, 0x00), VL8_W(0x0114, 0x00), VL8_W(0x0115, 0x00), VL8_W(0x0116, 0x42),
	VL8_W(0x0117, 0x00), VL8_W(0x000B, 0x00), VL8_RD(0x7FFF, 1), VL8_W(0x000C, 0x00),
	VL8_W(0x000B, 0x01),
	{vl53l8cx_k_poll_boot, 0, 0, 0, 0, 0},
	VL8_W(0x7FFF, 0x02),
	// Firmware checksum (0x812FFC & 0xFFFF)
	VL8_RD(0x2FFC, 4), VL8_HOOK(vl53l8cx_h_checksum),
	VL8_HOOK(vl53l8cx_h_init_tail)
};

#undef VL8_W
#undef VL8_RD
#undef VL8_WB
#undef VL8_POLL
#undef VL8_WAIT
#undef VL8_HOOK

static const uint8_t vl53l8cx_start_cmd[4] = {0x00, 0x03, 0x00, 0x00};

// ---- the driver ----

template <typename TTransport, uint8_t N>
template <typename... TArgs>
vl53l8cx<TTransport, N>::vl53l8cx(const vl53l8cx_param_t &param, TArgs&&... transportArgs)
	: base(vl53l8cx_init_state, vl53l8cx_error_state, vl53l8cx_bus_timeout_ms, std::forward<TArgs>(transportArgs)...) {
	applyParam(param);
	_next = _param;
	_reconfigure = false;
	_intPending = false;
	_newData = false;
	_resolution = 16;
	_streamCount = 255;
	_lastError = 0;
	_period = 0;
	_frameSize = 0;
	_phaseStart = _pollAt = _pollStart = 0;
	_corrupt = _late = 0;
	_forRes = 16;
	_script = vl53l8cx_init_script;
	_step = _sub = 0;
	_sent = 0;
	_polling = false;
	_dynCount = 0;
	_dynFull = false;
	memset(_hdr, 0, sizeof _hdr);
	memset(_small, 0, sizeof _small);
	memset(_cmd, 0, sizeof _cmd);
	memset(_dci, 0, sizeof _dci);
	memset(_buf, 0, sizeof _buf);
	memset(_offset, 0, sizeof _offset);
	onFail();
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::applyParam(const vl53l8cx_param_t &p){
	_param = p;
	if(_param.resolution != 64) _param.resolution = 16;
	const uint8_t maxHz = _param.resolution == 64 ? 15 : 60;	// general knowledge of ST's documentation
	if(_param.frequency_hz < 1) _param.frequency_hz = 1;
	if(_param.frequency_hz > maxHz) _param.frequency_hz = maxHz;
	if(_param.mode != vl53l8cx_autonomous) _param.mode = vl53l8cx_continuous;
	if(_param.integration_ms != 0){
		if(_param.integration_ms < 2) _param.integration_ms = 2;		// ST's set_integration_time_ms() limits
		if(_param.integration_ms > 1000) _param.integration_ms = 1000;
	}
	if(_param.sharpener_percent != 0xFF && _param.sharpener_percent > 99) _param.sharpener_percent = 99;
	if(_param.target_order > vl53l8cx_order_strongest) _param.target_order = vl53l8cx_order_keep;
	if(_param.poll_ms == 0) _param.poll_ms = 2;
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::reconfigure(const vl53l8cx_param_t &param){
	_next = param;
	_reconfigure = true;
	wake();
}

template <typename TTransport, uint8_t N>
uint32_t vl53l8cx<TTransport, N>::nextPollAt() const{
	return _param.use_interrupt ? _phaseStart + _period + _period / 2u : _phaseStart + (_period * 3u) / 4u;
}

template <typename TTransport, uint8_t N>
float vl53l8cx<TTransport, N>::getRange() const{
	int32_t best = -1;
	for(uint32_t k = 0; k < (uint32_t)_results.zones * N; ++k){
		if(!vl53l8cx_status_valid(_results.target_status[k])) continue;
		const int32_t d = _results.distance_mm[k] < 0 ? 0 : _results.distance_mm[k];
		if(best < 0 || d < best) best = d;
	}
	return best < 0 ? NAN : (float)best / 1000.0f;
}

// ---- building the steps ----

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::dyn(uint8_t kind, uint16_t addr, uint16_t len, uint8_t a, uint8_t b, uint8_t c){
	if(_dynCount >= kMaxDyn){ _dynFull = true; return; }	// can't happen: the most built is 67
	_dyn[_dynCount++] = Op{kind, a, b, c, addr, len};
}

// ST's dci_replace_data(): read, one byte changed, written.
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::dynDciReplace(uint16_t index, uint16_t size, uint8_t pos, uint8_t value){
	dyn(vl53l8cx_k_dci_rd, index, size);
	dyn(vl53l8cx_k_setb, 0, 0, pos, value);
	dyn(vl53l8cx_k_dci_wr, index, size);
}

// The rest of vl53l8cx_init(), after the checksum.
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::buildInitTail(){
	_dynCount = 0;
	// The offset data from NVM
	dyn(vl53l8cx_k_wblk, 0x2FD8, 40, vl53l8cx_src_nvm_cmd);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 0, 0xFF, 2);
	dyn(vl53l8cx_k_rd, vl53l8cx_ui_cmd_start, vl53l8cx_nvm_size);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_nvm);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_offset, 16);
	dyn(vl53l8cx_k_wblk, 0x2E18, vl53l8cx_offset_size, vl53l8cx_src_buf);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	// The default crosstalk
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_xtalk, 16);
	dyn(vl53l8cx_k_wblk, 0x2CF8, vl53l8cx_xtalk_size, vl53l8cx_src_buf);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	// The default configuration
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_config);
	dyn(vl53l8cx_k_wblk, 0x2C34, vl53l8cx_config_size, vl53l8cx_src_buf);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	// Pipe control, the targets per zone, single range
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_pipe);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_pipe_control, 4);
	if(N != 1) dynDciReplace(vl53l8cx_dci_fw_nb_target, 16, 0x0C, N);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_single_one);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_single_range, 4);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_configure);
}

// The parameters, as ST's set_...() calls in this order, then start_ranging().
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::buildConfigure(){
	_dynCount = 0;
	const bool r8 = _param.resolution == 64;
	// set_resolution()
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_dss_config, 16);
	dyn(vl53l8cx_k_setb, 0, 0, 0x04, r8 ? 16 : 64);
	dyn(vl53l8cx_k_setb, 0, 0, 0x06, r8 ? 16 : 64);
	dyn(vl53l8cx_k_setb, 0, 0, 0x09, r8 ? 1 : 4);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_dss_config, 16);
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_zone_config, 8);
	dyn(vl53l8cx_k_setb, 0, 0, 0x00, r8 ? 8 : 4);
	dyn(vl53l8cx_k_setb, 0, 0, 0x01, r8 ? 8 : 4);
	dyn(vl53l8cx_k_setb, 0, 0, 0x04, r8 ? 4 : 8);
	dyn(vl53l8cx_k_setb, 0, 0, 0x05, r8 ? 4 : 8);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_zone_config, 8);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_offset, _param.resolution);
	dyn(vl53l8cx_k_wblk, 0x2E18, vl53l8cx_offset_size, vl53l8cx_src_buf);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_xtalk, _param.resolution);
	dyn(vl53l8cx_k_wblk, 0x2CF8, vl53l8cx_xtalk_size, vl53l8cx_src_buf);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	// set_ranging_frequency_hz()
	dynDciReplace(vl53l8cx_dci_freq_hz, 4, 0x01, _param.frequency_hz);
	// set_ranging_mode()
	const bool cont = _param.mode == vl53l8cx_continuous;
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_ranging_mode, 8);
	dyn(vl53l8cx_k_setb, 0, 0, 0x01, cont ? 0x1 : 0x3);
	dyn(vl53l8cx_k_setb, 0, 0, 0x03, cont ? 0x3 : 0x2);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_ranging_mode, 8);
	dyn(vl53l8cx_k_hook, 0, 0, cont ? vl53l8cx_h_single_zero : vl53l8cx_h_single_one);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_single_range, 4);
	// set_integration_time_ms(): autonomous only
	if(!cont && _param.integration_ms != 0){
		dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_int_time, 20);
		dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_int_time);
		dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_int_time, 20);
	}
	// set_sharpener_percent(): ST's (percent * 255) / 100
	if(_param.sharpener_percent != 0xFF)
		dynDciReplace(vl53l8cx_dci_sharpener, 16, 0x0D, (uint8_t)((_param.sharpener_percent * 255) / 100));
	// set_target_order()
	if(_param.target_order != vl53l8cx_order_keep)
		dynDciReplace(vl53l8cx_dci_target_order, 4, 0x00, (uint8_t)_param.target_order);
	// start_ranging()
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_zone_config, 8);		// get_resolution()
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_resolution);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_output_list);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_output_list, 48);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_output_config);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_output_config, 8);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_output_enables);
	dyn(vl53l8cx_k_dci_wr, vl53l8cx_dci_output_enables, 16);
	dyn(vl53l8cx_k_w8, 0x7FFF, 0, 0x00);						// interrupt mode (xshut bypass)
	dyn(vl53l8cx_k_w8, 0x0009, 0, 0x05);
	dyn(vl53l8cx_k_w8, 0x7FFF, 0, 0x02);
	dyn(vl53l8cx_k_wblk, vl53l8cx_ui_cmd_end - 3, 4, vl53l8cx_src_start_cmd);
	dyn(vl53l8cx_k_poll, vl53l8cx_ui_cmd_status, 4, 1, 0xFF, 3);
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_ui_range, 12);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_check_size);
	dyn(vl53l8cx_k_dci_rd, vl53l8cx_dci_laser, 8);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_check_laser);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_ranging);
}

// stop_ranging()
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::buildStop(){
	_dynCount = 0;
	_lastError = 0;
	dyn(vl53l8cx_k_rd, 0x2FFC, 4);								// the auto-stop flag
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_stop_decide);		// 0x4FF: skip the next four
	dyn(vl53l8cx_k_w8, 0x7FFF, 0, 0x00);
	dyn(vl53l8cx_k_w8, 0x0015, 0, 0x16);						// provoke the MCU stop
	dyn(vl53l8cx_k_w8, 0x0014, 0, 0x01);
	dyn(vl53l8cx_k_poll_long, 0x0006, 1, 0, 0x80, 0x80);		// GO2 status 0: stopped
	dyn(vl53l8cx_k_rd, 0x0006, 1);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_stop_go2);			// bit 7: read status 1, else skip two
	dyn(vl53l8cx_k_rd, 0x0007, 1);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_stop_go2_check);
	dyn(vl53l8cx_k_w8, 0x7FFF, 0, 0x00);						// undo the MCU stop
	dyn(vl53l8cx_k_w8, 0x0014, 0, 0x00);
	dyn(vl53l8cx_k_w8, 0x0015, 0, 0x00);
	dyn(vl53l8cx_k_w8, 0x0009, 0, 0x04);						// stop the xshut bypass
	dyn(vl53l8cx_k_w8, 0x7FFF, 0, 0x02);
	dyn(vl53l8cx_k_hook, 0, 0, vl53l8cx_h_stopped);
}

// _send_offset_data(): the NVM's offset data, 4x4 averaged from 8x8,
// shifted by 8 bytes, ST's footer at 0x1E0.
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::buildOffset(uint8_t resolution){
	static const uint8_t dss4x4[8] = {0x0F, 0x04, 0x04, 0x00, 0x08, 0x10, 0x10, 0x07};
	static const uint8_t footer[8] = {0x00, 0x00, 0x00, 0x0F, 0x03, 0x01, 0x01, 0xE4};
	uint8_t *t = _buf;
	memcpy(t, _offset, vl53l8cx_offset_size);
	if(resolution == 16){
		memcpy(&t[0x10], dss4x4, sizeof dss4x4);
		vl53l8cx_swap(t, vl53l8cx_offset_size);
		// signal_grid: uint32[64] at 0x3C, range_grid: int16[64] at 0x140 (host order)
		for(int j = 0; j < 4; j++){
			for(int i = 0; i < 4; i++){
				const int b = (2 * i) + (16 * j);
				uint32_t s = 0;
				const int nb[4] = {b, b + 1, b + 8, b + 9};
				for(int q = 0; q < 4; q++) s += vl53l8cx_le32(&t[0x3C + 4 * nb[q]]);
				vl53l8cx_put_le32(&t[0x3C + 4 * (i + 4 * j)], s / 4u);
				int r = 0;
				for(int q = 0; q < 4; q++) r += (int16_t)((uint16_t)t[0x140 + 2 * nb[q]] | ((uint16_t)t[0x141 + 2 * nb[q]] << 8));
				const int16_t avg = (int16_t)(r / 4);
				t[0x140 + 2 * (i + 4 * j)] = (uint8_t)avg;
				t[0x141 + 2 * (i + 4 * j)] = (uint8_t)((uint16_t)avg >> 8);
			}
		}
		memset(&t[0x140 + 2 * 0x10], 0, 96);
		memset(&t[0x3C + 4 * 0x10], 0, 192);
		vl53l8cx_swap(t, vl53l8cx_offset_size);
	}
	for(uint32_t k = 0; k < vl53l8cx_offset_size - 4u; k++) t[k] = t[k + 8];
	memcpy(&t[0x1E0], footer, 8);
}

// _send_xtalk_data(): ST's default crosstalk, 4x4 averaged from 8x8.
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::buildXtalk(uint8_t resolution){
	static const uint8_t res4x4[8] = {0x0F, 0x04, 0x04, 0x17, 0x08, 0x10, 0x10, 0x07};
	static const uint8_t dss4x4[8] = {0x00, 0x78, 0x00, 0x08, 0x00, 0x00, 0x00, 0x08};
	static const uint8_t profile4x4[4] = {0xA0, 0xFC, 0x01, 0x00};
	uint8_t *t = _buf;
	memcpy(t, VL53L8CX_DEFAULT_XTALK, vl53l8cx_xtalk_size);
	if(resolution == 16){
		memcpy(&t[0x8], res4x4, sizeof res4x4);
		memcpy(&t[0x20], dss4x4, sizeof dss4x4);
		vl53l8cx_swap(t, vl53l8cx_xtalk_size);
		for(int j = 0; j < 4; j++){
			for(int i = 0; i < 4; i++){
				const int b = (2 * i) + (16 * j);
				const uint32_t s = vl53l8cx_le32(&t[0x34 + 4 * b]) + vl53l8cx_le32(&t[0x34 + 4 * (b + 1)])
						+ vl53l8cx_le32(&t[0x34 + 4 * (b + 8)]) + vl53l8cx_le32(&t[0x34 + 4 * (b + 9)]);
				vl53l8cx_put_le32(&t[0x34 + 4 * (i + 4 * j)], s / 4u);
			}
		}
		memset(&t[0x34 + 4 * 0x10], 0, 192);
		vl53l8cx_swap(t, vl53l8cx_xtalk_size);
		memcpy(&t[0x134], profile4x4, sizeof profile4x4);
		memset(&t[0x078], 0, 4);
	}
}

// ---- running the steps ----

template <typename TTransport, uint8_t N>
const uint8_t* vl53l8cx<TTransport, N>::source(uint8_t src) const{
	switch(src){
	case vl53l8cx_src_fw0: return &VL53L8CX_FIRMWARE[0];
	case vl53l8cx_src_fw1: return &VL53L8CX_FIRMWARE[0x8000];
	case vl53l8cx_src_fw2: return &VL53L8CX_FIRMWARE[0x10000];
	case vl53l8cx_src_nvm_cmd: return VL53L8CX_GET_NVM_CMD;
	case vl53l8cx_src_start_cmd: return vl53l8cx_start_cmd;
	default: return _buf;
	}
}

// SPI: the address with bit 15 clear to read, set to write, then the data.
template <typename TTransport, uint8_t N>
bool vl53l8cx<TTransport, N>::issueRead(uint16_t addr, uint8_t *dst, uint32_t len){
	_hdr[0] = (uint8_t)((addr & 0x7FFF) >> 8);
	_hdr[1] = (uint8_t)addr;
	return this->beginRead(_hdr, 2, dst, len);
}

template <typename TTransport, uint8_t N>
bool vl53l8cx<TTransport, N>::issueWrite(uint16_t addr, const uint8_t *src, uint32_t len){
	_hdr[0] = (uint8_t)((addr | 0x8000) >> 8);
	_hdr[1] = (uint8_t)addr;
	return this->beginWrite(_hdr, 2, src, len);
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::run(const Op *script, uint32_t nowMs){
	_script = script;
	_step = 0;
	_sub = 0;
	_sent = 0;
	_polling = false;
	enter(vl53l8cx_op_state, nowMs);
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::nextStep(uint32_t nowMs){
	++_step;
	_sub = 0;
	_sent = 0;
	_polling = false;
	enter(vl53l8cx_op_state, nowMs);
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::issueStep(uint32_t nowMs){
	const Op &op = _script[_step];
	switch(op.kind){
	case vl53l8cx_k_w8:
		_small[0] = op.a;
		issued(issueWrite(op.addr, _small, 1), vl53l8cx_wait_op_state, nowMs);
		break;
	case vl53l8cx_k_rd:
		issued(issueRead(op.addr, op.len <= 4 ? _small : _buf, op.len), vl53l8cx_wait_op_state, nowMs);
		break;
	case vl53l8cx_k_wblk:{
		const uint32_t left = op.len - _sent;
		const uint32_t n = left < vl53l8cx_chunk ? left : vl53l8cx_chunk;
		issued(issueWrite((uint16_t)(op.addr + _sent), source(op.a) + _sent, n), vl53l8cx_wait_op_state, nowMs);
		break;
	}
	case vl53l8cx_k_poll:
	case vl53l8cx_k_poll_long:
		if(!_polling){ _polling = true; _pollStart = nowMs; }
		issued(issueRead(op.addr, _small, op.len), vl53l8cx_wait_op_state, nowMs);
		break;
	case vl53l8cx_k_poll_boot:
		if(!_polling){ _polling = true; _pollStart = nowMs; }
		issued(issueRead(_sub == 0 ? 0x0006 : 0x0007, &_small[_sub], 1), vl53l8cx_wait_op_state, nowMs);
		break;
	case vl53l8cx_k_wait:
		enter(vl53l8cx_pause_state, nowMs);
		break;
	case vl53l8cx_k_dci_rd:
		if(_sub == 0){
			// dci_read_data(): the request ends at 0x2FFF
			const uint16_t size = op.len;
			const uint8_t cmd[12] = {(uint8_t)(op.addr >> 8), (uint8_t)op.addr, (uint8_t)((size & 0xFF0) >> 4),
					(uint8_t)((size & 0xF) << 4), 0x00, 0x00, 0x00, 0x0F, 0x00, 0x02, 0x00, 0x08};
			memcpy(_cmd, cmd, 12);
			issued(issueWrite(vl53l8cx_ui_cmd_end - 11, _cmd, 12), vl53l8cx_wait_op_state, nowMs);
		} else if(_sub == 1){
			if(!_polling){ _polling = true; _pollStart = nowMs; }
			issued(issueRead(vl53l8cx_ui_cmd_status, _small, 4), vl53l8cx_wait_op_state, nowMs);
		} else {
			issued(issueRead(vl53l8cx_ui_cmd_start, _cmd, (uint32_t)op.len + 12u), vl53l8cx_wait_op_state, nowMs);
		}
		break;
	case vl53l8cx_k_dci_wr:
		if(_sub == 0){
			// dci_write_data(): header, the data in the firmware's order, footer, ending at 0x2FFF
			const uint16_t size = op.len;
			_cmd[0] = (uint8_t)(op.addr >> 8);
			_cmd[1] = (uint8_t)op.addr;
			_cmd[2] = (uint8_t)((size & 0xFF0) >> 4);
			_cmd[3] = (uint8_t)((size & 0xF) << 4);
			memcpy(&_cmd[4], _dci, size);
			vl53l8cx_swap(&_cmd[4], size);
			const uint8_t footer[8] = {0x00, 0x00, 0x00, 0x0F, 0x05, 0x01,
					(uint8_t)((size + 8) >> 8), (uint8_t)((size + 8) & 0xFF)};
			memcpy(&_cmd[4 + size], footer, 8);
			issued(issueWrite((uint16_t)(vl53l8cx_ui_cmd_end - (size + 12) + 1), _cmd, (uint32_t)size + 12u),
					vl53l8cx_wait_op_state, nowMs);
		} else {
			if(!_polling){ _polling = true; _pollStart = nowMs; }
			issued(issueRead(vl53l8cx_ui_cmd_status, _small, 4), vl53l8cx_wait_op_state, nowMs);
		}
		break;
	case vl53l8cx_k_setb:
		_dci[op.a] = op.b;
		nextStep(nowMs);
		break;
	case vl53l8cx_k_hook:
		hook(op.a, nowMs);
		break;
	default:
		fail(nowMs);	// can't happen: every script ends in a hook
		break;
	}
}

// A poll's answer: ST's poll_for_answer() checks the MCU error (byte 2 at
// 0x7F or more, in a read of 4) before the answer itself.
template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::landStep(uint32_t nowMs){
	const Op &op = _script[_step];
	auto pollResult = [&](uint16_t size, uint8_t pos, uint8_t mask, uint8_t expected, uint32_t timeoutMs){
		if(size >= 4 && _small[2] >= 0x7F){
			_lastError = _small[2];
			fail(nowMs);
			return;
		}
		if((_small[pos] & mask) == expected){
			if(op.kind == vl53l8cx_k_dci_rd){
				_sub = 2;
				_polling = false;
				enter(vl53l8cx_op_state, nowMs);
			} else {
				nextStep(nowMs);
			}
		} else if((uint32_t)(nowMs - _pollStart) > timeoutMs){
			fail(nowMs);
		} else {
			enter(vl53l8cx_pause_state, nowMs);
		}
	};
	switch(op.kind){
	case vl53l8cx_k_wblk:
		_sent += (op.len - _sent) < vl53l8cx_chunk ? (op.len - _sent) : vl53l8cx_chunk;
		if(_sent < op.len) enter(vl53l8cx_op_state, nowMs);
		else nextStep(nowMs);
		break;
	case vl53l8cx_k_poll:
		pollResult(op.len, op.a, op.b, op.c, vl53l8cx_poll_timeout_ms);
		break;
	case vl53l8cx_k_poll_long:
		pollResult(op.len, op.a, op.b, op.c, vl53l8cx_stop_timeout_ms);
		break;
	case vl53l8cx_k_poll_boot:{
		// ST's poll_for_mcu_boot(): status 0 bit 7 and status 1 bit 0, or
		// status 0 bit 0, every 1 ms for 500 ms.
		const uint8_t s0 = _small[0];
		if(_sub == 0 && (s0 & 0x80)){
			_sub = 1;
			enter(vl53l8cx_op_state, nowMs);
			break;
		}
		if((_sub == 1 && (_small[1] & 0x01)) || (s0 & 0x01)){
			nextStep(nowMs);
		} else if((uint32_t)(nowMs - _pollStart) > vl53l8cx_boot_timeout_ms){
			fail(nowMs);
		} else {
			_sub = 0;
			enter(vl53l8cx_pause_state, nowMs);
		}
		break;
	}
	case vl53l8cx_k_dci_rd:
		if(_sub == 0){
			_sub = 1;
			enter(vl53l8cx_op_state, nowMs);
		} else if(_sub == 1){
			pollResult(4, 1, 0xFF, 3, vl53l8cx_poll_timeout_ms);
		} else {
			vl53l8cx_swap(_cmd, (uint32_t)op.len + 12u);
			memcpy(_dci, &_cmd[4], op.len);
			nextStep(nowMs);
		}
		break;
	case vl53l8cx_k_dci_wr:
		if(_sub == 0){
			_sub = 1;
			enter(vl53l8cx_op_state, nowMs);
		} else {
			pollResult(4, 1, 0xFF, 3, vl53l8cx_poll_timeout_ms);
		}
		break;
	default:
		nextStep(nowMs);
		break;
	}
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::hook(uint8_t which, uint32_t nowMs){
	const Op &op = _script[_step];
	switch(which){
	case vl53l8cx_h_checksum:{
		const uint32_t sum = ((uint32_t)_small[0] << 24) | ((uint32_t)_small[1] << 16) | ((uint32_t)_small[2] << 8) | _small[3];
		if(sum != vl53l8cx_checksum){ fail(nowMs); return; }	// ST's VL53L8CX_STATUS_FW_CHECKSUM_FAIL
		break;
	}
	case vl53l8cx_h_init_tail:
		buildInitTail();
		run(_dyn, nowMs);
		return;
	case vl53l8cx_h_nvm:
		memcpy(_offset, _buf, vl53l8cx_offset_size);
		break;
	case vl53l8cx_h_offset:
		buildOffset(op.b);
		break;
	case vl53l8cx_h_xtalk:
		buildXtalk(op.b);
		break;
	case vl53l8cx_h_config:
		memcpy(_buf, VL53L8CX_DEFAULT_CONFIGURATION, vl53l8cx_config_size);
		_buf[vl53l8cx_config_nbtar_pos] = N == 1 ? 2 : N;	// ST's VL53L8CX_FW_NBTAR_RANGING
		break;
	case vl53l8cx_h_pipe:{
		const uint8_t pipe[4] = {N, 0x00, 0x01, 0x00};
		memcpy(_dci, pipe, 4);
		break;
	}
	case vl53l8cx_h_single_one:
		vl53l8cx_put_le32(_dci, 1);
		break;
	case vl53l8cx_h_single_zero:
		vl53l8cx_put_le32(_dci, 0);
		break;
	case vl53l8cx_h_configure:
		buildConfigure();
		if(_dynFull){ fail(nowMs); return; }
		run(_dyn, nowMs);
		return;
	case vl53l8cx_h_int_time:
		vl53l8cx_put_le32(_dci, (uint32_t)_param.integration_ms * 1000u);
		break;
	case vl53l8cx_h_resolution:
		_resolution = (uint8_t)(_dci[0] * _dci[1]);
		break;
	case vl53l8cx_h_output_list:{
		// start_ranging(): each enabled block's size set for the
		// resolution, and the frame's size added up as ST does.
		const uint32_t *bh = N == 1 ? vl53l8cx_bh_one : vl53l8cx_bh_multi;
		uint32_t out[12];
		uint32_t size = 0;
		const uint32_t enables[4] = {vl53l8cx_output_enables0, 0, 0, 0xC0000000u};
		for(uint32_t i = 0; i < 12; i++){
			out[i] = bh[i];
			if(out[i] == 0 || (enables[i / 32] & (1u << (i % 32))) == 0) continue;
			const uint32_t type = out[i] & 0xFu;
			uint32_t bsize = (out[i] >> 4) & 0xFFFu;
			const uint32_t idx = out[i] >> 16;
			if(type >= 0x1 && type < 0xD){
				if(idx >= 0x54D0 && idx < 0x54D0 + 960) bsize = _resolution;
				else bsize = (uint32_t)_resolution * N;
				out[i] = (out[i] & ~(0xFFFu << 4)) | ((bsize & 0xFFFu) << 4);
				size += type * bsize;
			} else {
				size += bsize;
			}
			size += 4;
		}
		size += 24;
		_frameSize = size;
		_streamCount = 255;
		for(uint32_t i = 0; i < 12; i++) vl53l8cx_put_le32(&_dci[4 * i], out[i]);
		if(_frameSize > kBuf){ fail(nowMs); return; }	// can't happen: kBuf is the 8x8 frame
		break;
	}
	case vl53l8cx_h_output_config:
		vl53l8cx_put_le32(&_dci[0], _frameSize);
		vl53l8cx_put_le32(&_dci[4], 12 + 1);
		break;
	case vl53l8cx_h_output_enables:
		vl53l8cx_put_le32(&_dci[0], vl53l8cx_output_enables0);
		vl53l8cx_put_le32(&_dci[4], 0);
		vl53l8cx_put_le32(&_dci[8], 0);
		vl53l8cx_put_le32(&_dci[12], 0xC0000000u);
		break;
	case vl53l8cx_h_check_size:
		if((uint32_t)(_dci[8] | (_dci[9] << 8)) != _frameSize){ fail(nowMs); return; }	// ST's STATUS_ERROR
		break;
	case vl53l8cx_h_check_laser:
		if(_dci[6] != 0){ _lastError = _dci[6]; fail(nowMs); return; }	// ST's STATUS_LASER_SAFETY
		break;
	case vl53l8cx_h_ranging:
		_period = 1000u / _param.frequency_hz;
		_intPending = false;
		_phaseStart = nowMs;
		_pollAt = nextPollAt();
		enter(vl53l8cx_ranging_state, nowMs);
		return;
	case vl53l8cx_h_stop_decide:
		// ST skips the MCU stop when the firmware has stopped by itself
		if(vl53l8cx_le32(_small) == 0x4FFu) _step = (uint8_t)(_step + 4);
		break;
	case vl53l8cx_h_stop_go2:
		if((_small[0] & 0x80) == 0) _step = (uint8_t)(_step + 2);
		break;
	case vl53l8cx_h_stop_go2_check:
		if(_small[0] != 0x84 && _small[0] != 0x85) _lastError = _small[0];	// ST's stop reports it; the undo still runs
		break;
	case vl53l8cx_h_stopped:
		if(_lastError != 0){ fail(nowMs); return; }
		applyParam(_next);
		buildConfigure();
		if(_dynFull){ fail(nowMs); return; }
		run(_dyn, nowMs);
		return;
	default:
		fail(nowMs);
		return;
	}
	nextStep(nowMs);
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::main(uint32_t nowMs){
	switch(_state){
	case vl53l8cx_init_state:
		if(_reconfigure){ _reconfigure = false; applyParam(_next); }
		_intPending = false;
		_lastError = 0;
		_dynFull = false;
		if(_param.pins){
			_param.pins->lpn(false);
			enter(vl53l8cx_lpn_low_state, nowMs);
		} else {
			run(vl53l8cx_init_script, nowMs);
		}
		break;
	case vl53l8cx_lpn_low_state:
		if(settled(nowMs, vl53l8cx_lpn_low_ms, vl53l8cx_lpn_low_state)){
			_param.pins->lpn(true);
			run(vl53l8cx_init_script, nowMs);
		}
		break;

	// ---- the scripts ----
	case vl53l8cx_op_state:
		issueStep(nowMs);
		break;
	case vl53l8cx_wait_op_state:{
		const uint8_t k = _script[_step].kind;
		const bool polling = k == vl53l8cx_k_poll || k == vl53l8cx_k_poll_long || k == vl53l8cx_k_poll_boot
				|| ((k == vl53l8cx_k_dci_rd || k == vl53l8cx_k_dci_wr) && _sub == 1);
		if(polling){
			// A failed read while the firmware is busy is "not yet": only the timeout fails.
			if(!finished(nowMs)) break;
			if(this->lastOpFailed()){
				const uint32_t limit = k == vl53l8cx_k_poll_long ? vl53l8cx_stop_timeout_ms
						: k == vl53l8cx_k_poll_boot ? vl53l8cx_boot_timeout_ms : vl53l8cx_poll_timeout_ms;
				if((uint32_t)(nowMs - _pollStart) > limit) fail(nowMs);
				else enter(vl53l8cx_pause_state, nowMs);
				break;
			}
			landStep(nowMs);
		} else if(landed(nowMs)){
			landStep(nowMs);
		}
		break;
	}
	case vl53l8cx_pause_state:{
		const Op &op = _script[_step];
		const uint32_t ms = op.kind == vl53l8cx_k_wait ? op.len
				: op.kind == vl53l8cx_k_poll_boot ? 1u : vl53l8cx_poll_pause_ms;
		if(settled(nowMs, ms, vl53l8cx_op_state) && op.kind == vl53l8cx_k_wait) nextStep(nowMs);
		break;
	}

	// ---- ranging ----
	case vl53l8cx_ranging_state:
		if(_reconfigure){
			_reconfigure = false;
			buildStop();
			run(_dyn, nowMs);	// then vl53l8cx_h_stopped sets up _next
			break;
		}
		if((uint32_t)(nowMs - _phaseStart) > 2u * _period + vl53l8cx_frame_margin_ms){
			fail(nowMs);	// no frames
			break;
		}
		if(_intPending || (int32_t)(nowMs - _pollAt) >= 0){
			_intPending = false;
			enter(vl53l8cx_ready_state, nowMs);
		} else {
			const uint32_t left = _pollAt - nowMs;
			sleep(left < vl53l8cx_request_poll_ms ? left : vl53l8cx_request_poll_ms);
		}
		break;
	case vl53l8cx_ready_state:
		issued(issueRead(0x0000, _small, 4), vl53l8cx_wait_ready_state, nowMs);
		break;
	case vl53l8cx_wait_ready_state:
		if(landed(nowMs)){
			// check_data_ready()
			const uint8_t *s = _small;
			if(s[0] != _streamCount && s[0] != 255 && s[1] == 0x5 && (s[2] & 0x5) == 0x5 && (s[3] & 0x10) == 0x10){
				_streamCount = s[0];
				enter(vl53l8cx_frame_state, nowMs);
			} else if(s[3] & 0x80){
				_lastError = s[2];	// the GO2 error status
				fail(nowMs);
			} else {
				const bool early = _param.use_interrupt && (int32_t)(nowMs - nextPollAt()) < 0;
				_pollAt = early ? nextPollAt() : nowMs + _param.poll_ms;
				enter(vl53l8cx_ranging_state, nowMs);
			}
		}
		break;
	case vl53l8cx_frame_state:
		issued(issueRead(0x0000, _buf, _frameSize), vl53l8cx_wait_frame_state, nowMs);
		break;
	case vl53l8cx_wait_frame_state:
		if(landed(nowMs)){
			if((uint32_t)(nowMs - _phaseStart) > _period + _period / 2u + _param.poll_ms) ++_late;
			_phaseStart = nowMs;
			_pollAt = nextPollAt();
			if(parseFrame(nowMs)) _newData = true;
			else ++_corrupt;
			enter(vl53l8cx_ranging_state, nowMs);
		}
		break;

	case vl53l8cx_error_state:
		if(errorCleared(nowMs, vl53l8cx_error_backoff_ms)){
			enter(vl53l8cx_init_state, nowMs);
		}
		break;
	default:
		enter(vl53l8cx_init_state, nowMs);
		break;
	}
}

template <typename TTransport, uint8_t N>
bool vl53l8cx<TTransport, N>::settled(uint32_t nowMs, uint32_t ms, vl53l8cx_state_t next){
	if(elapsed(nowMs, ms)){
		enter(next, nowMs);
		return true;
	}
	sleepRemaining(nowMs, ms);
	return false;
}

// get_ranging_data(): the frame's blocks from byte 16, each a header
// (type 4 bits, size 12, index 16) and its data, in the firmware's word
// order; ST swaps the whole frame to host order first, here each byte is
// read through sw(). Then ST's conversions.
template <typename TTransport, uint8_t N>
bool vl53l8cx<TTransport, N>::parseFrame(uint32_t nowMs){
	const uint8_t *raw = _buf;
	const uint32_t size = _frameSize;
	auto sw = [raw](uint32_t p) -> uint8_t { return raw[(p & ~3u) | (3u - (p & 3u))]; };
	auto be32 = [raw](uint32_t p) -> uint32_t {
		return ((uint32_t)raw[p] << 24) | ((uint32_t)raw[p + 1] << 16) | ((uint32_t)raw[p + 2] << 8) | raw[p + 3];
	};
	// Header and footer IDs must match (a frame half overwritten doesn't)
	const uint16_t headerId = (uint16_t)((sw(8) << 8) | sw(9));
	const uint16_t footerId = (uint16_t)((sw(size - 4) << 8) | sw(size - 3));
	if(headerId != footerId) return false;

	const bool multi = N != 1;
	const uint16_t idxAmbient = 0x54D0, idxSpads = 0x55D0, idxMeta = 0x54B4;
	const uint16_t idxNbTarget = multi ? 0x57D0 : 0xDB84;
	const uint16_t idxSignal = multi ? 0x5890 : 0xDBC4;
	const uint16_t idxSigma = multi ? 0x6490 : 0xDEC4;
	const uint16_t idxDistance = multi ? 0x6690 : 0xDF44;
	const uint16_t idxReflect = multi ? 0x6A90 : 0xE044;
	const uint16_t idxStatus = multi ? 0x6B90 : 0xE084;

	results_t &r = _results;
	memset(&r, 0, sizeof r);
	const uint32_t zones = _resolution;
	for(uint32_t i = 16; i + 4 <= size; i += 4){
		const uint32_t w = be32(i);
		const uint32_t type = w & 0xFu, bsize = (w >> 4) & 0xFFFu, idx = w >> 16;
		const uint32_t msize = (type > 0x1 && type < 0xD) ? type * bsize : bsize;
		const uint32_t d = i + 4;
		if(d + msize <= size){
			if(idx == idxMeta){
				r.silicon_temp_c = (int8_t)sw(i + 12);
			} else if(idx == idxAmbient){
				for(uint32_t k = 0; k < msize / 4 && k < 64; k++) r.ambient_per_spad[k] = be32(d + 4 * k);
			} else if(idx == idxSpads){
				for(uint32_t k = 0; k < msize / 4 && k < 64; k++) r.nb_spads_enabled[k] = be32(d + 4 * k);
			} else if(idx == idxNbTarget){
				for(uint32_t k = 0; k < msize && k < 64; k++) r.nb_target_detected[k] = sw(d + k);
			} else if(idx == idxSignal){
				for(uint32_t k = 0; k < msize / 4 && k < 64u * N; k++) r.signal_per_spad[k] = be32(d + 4 * k);
			} else if(idx == idxSigma){
				for(uint32_t k = 0; k < msize / 2 && k < 64u * N; k++)
					r.range_sigma_mm[k] = (uint16_t)(sw(d + 2 * k) | (sw(d + 2 * k + 1) << 8));
			} else if(idx == idxDistance){
				for(uint32_t k = 0; k < msize / 2 && k < 64u * N; k++)
					r.distance_mm[k] = (int16_t)(uint16_t)(sw(d + 2 * k) | (sw(d + 2 * k + 1) << 8));
			} else if(idx == idxReflect){
				for(uint32_t k = 0; k < msize && k < 64u * N; k++) r.reflectance[k] = sw(d + k);
			} else if(idx == idxStatus){
				for(uint32_t k = 0; k < msize && k < 64u * N; k++) r.target_status[k] = sw(d + k);
			}
		}
		i += msize;
	}
	// ST's conversions (VL53L8CX_USE_RAW_FORMAT not defined)
	for(uint32_t z = 0; z < zones; z++) r.ambient_per_spad[z] /= 2048u;
	for(uint32_t k = 0; k < zones * N; k++){
		r.distance_mm[k] = (int16_t)(r.distance_mm[k] / 4);
		r.reflectance[k] = (uint8_t)(r.reflectance[k] / 2);
		r.range_sigma_mm[k] = (uint16_t)(r.range_sigma_mm[k] / 128);
		r.signal_per_spad[k] /= 2048u;
	}
	for(uint32_t z = 0; z < zones; z++){
		if(r.nb_target_detected[z] == 0){
			for(uint32_t t = 0; t < N; t++) r.target_status[N * z + t] = 255;
		}
	}
	r.zones = (uint8_t)zones;
	r.stream_count = raw[0];
	r.at_ms = nowMs;
	return true;
}

template <typename TTransport, uint8_t N>
bool vl53l8cx<TTransport, N>::newData(){
	const bool n = _newData;
	_newData = false;
	return n;
}

template <typename TTransport, uint8_t N>
void vl53l8cx<TTransport, N>::onFail(){
	memset(&_results, 0, sizeof _results);	// zones 0: no frame
}

} /* namespace VL53 */

#endif /* VL53L8CX_TPP_ */
