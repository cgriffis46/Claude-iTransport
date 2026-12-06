/*
 * hts221.tpp
 *
 *  hts221's member definitions. hts221.h includes this file at its end:
 *  include hts221.h, not this file.
 */

#ifndef HTS221_TPP_
#define HTS221_TPP_

#include "../inc/hts221.h"

namespace HTS221 {

template <typename TTransport>
template <typename... TArgs>
hts221<TTransport>::hts221(const hts221_param_t &param, TArgs&&... transportArgs)
	: base(hts221_init_state, hts221_error_state, hts221_bus_timeout_ms, std::forward<TArgs>(transportArgs)...) {
	_param=param;
	_cal=hts221_calib_t();
	_nextLook=0;
	_lastNew=0;
	_startMeasurement=false;
	_retried=false;
	_newData=false;
	_first=true;
	_humidity=NAN;
	_temperature=NAN;
	_rawH=0;
	_rawT=0;
	_readings=0;
	_staleRestarts=0;
	_id=0;
	_status=0;
	for(uint8_t i=0;i<HTS221_CALIB_LEN;i++) _calib[i]=0;
	for(uint8_t i=0;i<HTS221_DATA_LEN;i++) _data[i]=0;
}

// Little-endian int16 as ST builds it: (hi * 256) + lo, stored in an int16_t.
static inline int16_t hts221_le16(const uint8_t* p){
	const uint16_t u=(uint16_t)(((uint16_t)p[1]<<8)|p[0]);
	return (u&0x8000u) ? (int16_t)((int32_t)u-0x10000) : (int16_t)u;
}

template <typename TTransport>
bool hts221<TTransport>::decodeCalibration(const uint8_t* c, hts221_calib_t& out){
	// Offsets from 0x30: H0_rH_x2 0, H1_rH_x2 1, T0_degC_x8 2, T1_degC_x8 3,
	// T1/T0 msb 5, H0_T0_OUT 6..7, H1_T0_OUT 10..11, T0_OUT 12..13, T1_OUT 14..15.
	out.h_y0=c[0]/2.0f;
	out.h_y1=c[1]/2.0f;
	out.t_y0=(((c[5]&0x03)*256)+c[2])/8.0f;
	out.t_y1=((((c[5]>>2)&0x03)*256)+c[3])/8.0f;
	out.h_x0=hts221_le16(&c[6])*1.0f;
	out.h_x1=hts221_le16(&c[10])*1.0f;
	out.t_x0=hts221_le16(&c[12])*1.0f;
	out.t_x1=hts221_le16(&c[14])*1.0f;
	return out.h_x0!=out.h_x1 && out.t_x0!=out.t_x1;
}

template <typename TTransport>
float hts221<TTransport>::interpolate(float x0, float y0, float x1, float y1, float x){
	return (((y1-y0)*x)+((x1*y0)-(x0*y1)))/(x1-x0);	// ST's Linear_Interpolation()
}

template <typename TTransport>
float hts221<TTransport>::humidityFrom(const hts221_calib_t& c, int16_t raw){
	float v=interpolate(c.h_x0,c.h_y0,c.h_x1,c.h_y1,(float)raw);
	if(v<0.0f) v=0.0f;
	if(v>100.0f) v=100.0f;
	return v;
}

template <typename TTransport>
float hts221<TTransport>::temperatureFrom(const hts221_calib_t& c, int16_t raw){
	return interpolate(c.t_x0,c.t_y0,c.t_x1,c.t_y1,(float)raw);
}

template <typename TTransport>
uint32_t hts221<TTransport>::staleMs() const {
	const uint32_t odrMs=_param.odr==hts221_odr_12hz5?80u:_param.odr==hts221_odr_7hz?143u:1000u;
	const uint32_t longer=_param.period_ms>odrMs?_param.period_ms:odrMs;
	return 3u*longer+hts221_stale_extra_ms;
}

template <typename TTransport>
void hts221<TTransport>::startMeasurement(){
	_startMeasurement=true;
}

template <typename TTransport>
bool hts221<TTransport>::newData(){
	const bool n=_newData;
	_newData=false;
	return n;
}

template <typename TTransport>
void hts221<TTransport>::main(uint32_t nowMs){
	switch(_state){
	case hts221_init_state:
		_first=true;
		if(_param.period_ms==0||_param.odr<hts221_odr_1hz||_param.odr>hts221_odr_12hz5){
			fail(nowMs);
		} else if(this->checkDevice()){
			enter(hts221_id_state,nowMs);
		} else {
			fail(nowMs);
		}
		break;
	case hts221_id_state:
		issued(this->readRegs((uint8_t)(hts221_who_am_i|HTS221_AUTO_INCREMENT),&_id,1),hts221_wait_id_state,nowMs);
		break;
	case hts221_wait_id_state:
		if(landed(nowMs)){
			if(_id==HTS221_WHO_AM_I_VALUE) enter(hts221_calib_state,nowMs);
			else fail(nowMs);	// not an HTS221 (nothing written to it)
		}
		break;
	case hts221_calib_state:
		issued(this->readRegs((uint8_t)(hts221_calib|HTS221_AUTO_INCREMENT),_calib,HTS221_CALIB_LEN),hts221_wait_calib_state,nowMs);
		break;
	case hts221_wait_calib_state:
		if(landed(nowMs)){
			if(decodeCalibration(_calib,_cal)) enter(hts221_off_state,nowMs);
			else fail(nowMs);
		}
		break;
	case hts221_off_state:
		issued(this->writeReg((uint8_t)hts221_ctrl_reg1,(uint8_t)0),hts221_wait_off_state,nowMs);
		break;
	case hts221_wait_off_state:
		if(landed(nowMs)) enter(hts221_on_state,nowMs);
		break;
	case hts221_on_state:
		issued(this->writeReg((uint8_t)hts221_ctrl_reg1,ctrlReg1(_param.odr)),hts221_wait_on_state,nowMs);
		break;
	case hts221_wait_on_state:
		if(landed(nowMs)){
			_lastNew=nowMs;
			enter(hts221_done_state,nowMs);
		}
		break;
	case hts221_done_state:
		if(_first||_startMeasurement){
			// The first result comes an output period after switching on;
			// the STATUS reads until then find nothing and look again.
			_nextLook=nowMs;
			_retried=false;
			_first=false;
			_startMeasurement=false;
		}
		if((int32_t)(nowMs-_nextLook)>=0){
			enter(hts221_status_state,nowMs);
		} else {
			const uint32_t left=_nextLook-nowMs;
			sleep(left<hts221_request_poll_ms?left:hts221_request_poll_ms);
		}
		break;
	case hts221_status_state:
		issued(this->readRegs((uint8_t)(hts221_status|HTS221_AUTO_INCREMENT),&_status,1),hts221_wait_status_state,nowMs);
		break;
	case hts221_wait_status_state:
		if(landed(nowMs)){
			if((_status&(HTS221_STATUS_T_DA|HTS221_STATUS_H_DA))==(HTS221_STATUS_T_DA|HTS221_STATUS_H_DA)){
				enter(hts221_read_state,nowMs);
			} else if((uint32_t)(nowMs-_lastNew)>=staleMs()){
				++_staleRestarts;
				fail(nowMs);	// switched off (a power cut resets CTRL_REG1) or stopped
			} else {
				// Not yet: look again a tenth of a period on.
				_nextLook=nowMs+retryMs();
				_retried=true;
				enter(hts221_done_state,nowMs);
			}
		}
		break;
	case hts221_read_state:
		issued(this->readRegs((uint8_t)(hts221_humidity_out_l|HTS221_AUTO_INCREMENT),_data,HTS221_DATA_LEN),hts221_wait_read_state,nowMs);
		break;
	case hts221_wait_read_state:
		if(landed(nowMs)){
			_rawH=hts221_le16(&_data[0]);
			_rawT=hts221_le16(&_data[2]);
			_humidity=humidityFrom(_cal,_rawH);
			_temperature=temperatureFrom(_cal,_rawT);
			_newData=true;
			++_readings;
			_lastNew=nowMs;
			// Start to start: the next look a period after this one was due,
			// or a period from now if that has already passed. A result
			// found only on a second look means the chip's own output comes
			// later than we look: follow it, counting from now.
			_nextLook=(_retried?nowMs:_nextLook)+_param.period_ms;
			if((int32_t)(nowMs-_nextLook)>=0) _nextLook=nowMs+_param.period_ms;
			_retried=false;
			enter(hts221_done_state,nowMs);
		}
		break;
	case hts221_error_state:
		if(errorCleared(nowMs,hts221_error_backoff_ms)){
			enter(hts221_init_state,nowMs);
		}
		break;
	}
}

} /* namespace HTS221 */

#endif /* HTS221_TPP_ */
