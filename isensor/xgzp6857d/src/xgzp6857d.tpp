/*
 * xgzp6857d.tpp
 *
 *  xgzp6857d's member definitions. xgzp6857d.h includes this file at its
 *  end, since templates have to be visible wherever they are used:
 *  include xgzp6857d.h, not this file.
 */

#ifndef XGZP6857D_TPP_
#define XGZP6857D_TPP_

#include "../inc/xgzp6857d.h"

namespace XGZP6857D {

template <typename TTransport>
template <typename... TArgs>
xgzp6857d<TTransport>::xgzp6857d(const xgzp6857d_param_t &param, TArgs&&... transportArgs)
	: base(xgzp6857d_init_state, xgzp6857d_error_state, xgzp6857d_bus_timeout_ms, std::forward<TArgs>(transportArgs)...) {
	_param=param;
	_periodStart=0;
	_phaseStart=0;
	_startMeasurement=false;
	_newData=false;
	_first=true;
	_pressure=NAN;
	_temperature=NAN;
	_rawPressure=0;
	_readings=0;
	_sysConfig=0;
	_cmd=0;
	for(uint8_t i=0;i<XGZP6857D_DATA_LEN;i++) _data[i]=0;
}

template <typename TTransport>
int32_t xgzp6857d<TTransport>::pressureCounts(const uint8_t* d){
	const uint32_t u=((uint32_t)d[0]<<16)|((uint32_t)d[1]<<8)|d[2];
	// Two's complement, 24 bits: sign extended without shifting a negative.
	return (u&0x800000u) ? (int32_t)u-(int32_t)0x1000000 : (int32_t)u;
}

template <typename TTransport>
int16_t xgzp6857d<TTransport>::temperatureCounts(const uint8_t* d){
	const uint16_t u=(uint16_t)(((uint16_t)d[3]<<8)|d[4]);
	return (u&0x8000u) ? (int16_t)((int32_t)u-0x10000) : (int16_t)u;
}

template <typename TTransport>
void xgzp6857d<TTransport>::startMeasurement(){
	_startMeasurement=true;
}

template <typename TTransport>
bool xgzp6857d<TTransport>::newData(){
	const bool n=_newData;
	_newData=false;
	return n;
}

template <typename TTransport>
void xgzp6857d<TTransport>::main(uint32_t nowMs){
	switch(_state){
	case xgzp6857d_init_state:
		_first=true;
		if(_param.k==0){
			fail(nowMs);	// no range given: nothing could be reported right
		} else if(this->checkDevice()){
			enter(xgzp6857d_sys_config_state,nowMs);
		} else {
			fail(nowMs);
		}
		break;
	// The system configuration register's value isn't checked (neither
	// source gives its reset value): reading it at all is the check that
	// the part answers register reads, not only its address.
	case xgzp6857d_sys_config_state:
		issued(this->readRegs(xgzp6857d_sys_config,&_sysConfig,1),xgzp6857d_wait_sys_config_state,nowMs);
		break;
	case xgzp6857d_wait_sys_config_state:
		if(landed(nowMs)){
			enter(xgzp6857d_done_state,nowMs);
		}
		break;
	case xgzp6857d_done_state:
		if(_first||_startMeasurement||(uint32_t)(nowMs-_periodStart)>=_param.period_ms){
			if(_first||_startMeasurement){
				_periodStart=nowMs;
			} else {
				nextPeriod(_periodStart,nowMs,_param.period_ms);
			}
			_first=false;
			_startMeasurement=false;
			enter(xgzp6857d_start_state,nowMs);
		} else {
			const uint32_t left=_param.period_ms-(nowMs-_periodStart);
			sleep(left<xgzp6857d_request_poll_ms?left:xgzp6857d_request_poll_ms);
		}
		break;
	case xgzp6857d_start_state:
		issued(this->writeReg(xgzp6857d_cmd,(uint8_t)(XGZP6857D_CMD_SCO|XGZP6857D_CMD_COMBINED)),xgzp6857d_wait_start_state,nowMs);
		break;
	case xgzp6857d_wait_start_state:
		if(landed(nowMs)){
			_phaseStart=nowMs;
			enter(xgzp6857d_converting_state,nowMs);
		}
		break;
	case xgzp6857d_converting_state:
		if(elapsed(nowMs,xgzp6857d_conversion_ms)){
			enter(xgzp6857d_poll_state,nowMs);
		} else {
			sleepRemaining(nowMs,xgzp6857d_conversion_ms);
		}
		break;
	case xgzp6857d_poll_state:
		issued(this->readRegs(xgzp6857d_cmd,&_cmd,1),xgzp6857d_wait_poll_state,nowMs);
		break;
	case xgzp6857d_wait_poll_state:
		if(landed(nowMs)){
			if(!(_cmd&XGZP6857D_CMD_SCO)){
				enter(xgzp6857d_read_state,nowMs);
			} else if((uint32_t)(nowMs-_phaseStart)>=xgzp6857d_phase_timeout_ms){
				fail(nowMs);	// the conversion never finished
			} else {
				enter(xgzp6857d_poll_pause_state,nowMs);
			}
		}
		break;
	case xgzp6857d_poll_pause_state:
		if(elapsed(nowMs,xgzp6857d_poll_ms)){
			enter(xgzp6857d_poll_state,nowMs);
		} else {
			sleepRemaining(nowMs,xgzp6857d_poll_ms);
		}
		break;
	case xgzp6857d_read_state:
		issued(this->readRegs(xgzp6857d_data,_data,XGZP6857D_DATA_LEN),xgzp6857d_wait_read_state,nowMs);
		break;
	case xgzp6857d_wait_read_state:
		if(landed(nowMs)){
			_rawPressure=pressureCounts(_data);
			_pressure=(float)_rawPressure/(float)_param.k;
			_temperature=(float)temperatureCounts(_data)/256.0f;
			_newData=true;
			++_readings;
			enter(xgzp6857d_done_state,nowMs);
		}
		break;
	case xgzp6857d_error_state:
		if(errorCleared(nowMs,xgzp6857d_error_backoff_ms)){
			enter(xgzp6857d_init_state,nowMs);
		}
		break;
	}
}

} /* namespace XGZP6857D */

#endif /* XGZP6857D_TPP_ */
