/*
 * xgzp6857d.h
 *
 *  CFSensor XGZP6857D (and the XGZP68xxD family's other ranges) gauge
 *  pressure sensor, I2C, non-blocking state machine.
 *
 *  The bus is chosen by the template argument. xgzp6857d<TTransport>
 *  inherits from TTransport, which must be an ISensorTransport
 *  (itransport/inc/ISensorTransport.h):
 *
 *      xgzp6857d<EspIdfI2CTransport>  dip(param, &i2c0, XGZP6857D_I2C_ADDR, i2c0Mutex);
 *
 *  Everything after param goes to the transport's own constructor.
 *  This file includes no HAL and no RTOS header.
 *
 *  Call main(now) every pass of the loop. It never waits on the bus:
 *  each register access is one state that issues it and one state that
 *  waits for it to land. When a state has nothing to do it calls sleep(),
 *  an empty stub here; xxgzp6857d.h sleeps with osDelay().
 *
 *  What it does: reads the system configuration register (0xA5) once as
 *  a check that something answers at the address, then every
 *  param.period_ms (start to start), or at once when startMeasurement()
 *  asks: writes 0x0A to the command register (0x30: Sco, bit 3, starts a
 *  conversion; measurement control 010, a combined pressure and
 *  temperature conversion), waits conversion_ms, polls the command
 *  register until Sco clears (phase_timeout_ms in all), and reads five
 *  bytes from 0x06: pressure, 24 bit two's complement, then temperature,
 *  16 bit two's complement, both most significant byte first.
 *
 *      pressure (Pa)      = raw / param.k
 *      temperature (C)    = raw / 256
 *
 *  K depends on the part's range (Zephyr's cfsensor,xgzp68xxd binding):
 *  1-2 kPa 4096, 2-4 kPa 2048, 4-8 kPa 1024, 8-16 kPa 512, 16-32 kPa 256,
 *  32-65 kPa 128, 65-130 kPa 64. A 0-10 kPa part (XGZP6857D010KPG) is 512.
 *
 *  Where the numbers come from: two independent open drivers that agree
 *  (ESPHome's xgzp68xx component and Zephyr's xgzp68xxd driver: address
 *  0x6D, command 0x0A to 0x30, Sco polled, 0x06..0x0A, the K table, /256).
 *  CFSensor's datasheet (V2.9) could not be downloaded here, so none of
 *  it is checked against the maker's own document. The oversampling
 *  register (0xA6) is left as the factory set it: changing it means a
 *  read-modify-write of bits neither source documents.
 *
 *  Not run against a chip.
 */

#ifndef XGZP6857D_H_
#define XGZP6857D_H_

#include <stdint.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "ISensorTransport.h"
#include "SensorStateMachine.h"

namespace XGZP6857D {

#define XGZP6857D_I2C_ADDR 0x6D		// 7 bit

typedef enum xgzp6857d_register_t{
	xgzp6857d_data = 0x06,			// 0x06..0x08 pressure, 0x09..0x0A temperature
	xgzp6857d_cmd = 0x30,
	xgzp6857d_sys_config = 0xA5,
	xgzp6857d_p_config = 0xA6
}xgzp6857d_register_t;

#define XGZP6857D_CMD_SCO       0x08	// set to start; reads back set until the conversion is done
#define XGZP6857D_CMD_COMBINED  0x02	// measurement control: pressure and temperature
#define XGZP6857D_DATA_LEN      5

// Every bus access is two states: one that issues it and a wait state
// that it lands in.
typedef enum xgzp6857d_state_t{
	xgzp6857d_init_state,				// check a device answers
	xgzp6857d_sys_config_state,			// issue the system configuration read
	xgzp6857d_wait_sys_config_state,
	xgzp6857d_done_state,				// between readings
	xgzp6857d_start_state,				// issue the conversion command
	xgzp6857d_wait_start_state,
	xgzp6857d_converting_state,			// conversion time
	xgzp6857d_poll_state,				// issue the command register read
	xgzp6857d_wait_poll_state,
	xgzp6857d_poll_pause_state,			// Sco still set: wait before polling again
	xgzp6857d_read_state,				// issue the five byte read
	xgzp6857d_wait_read_state,
	xgzp6857d_error_state				// pause, then start again from xgzp6857d_init_state
}xgzp6857d_state_t;

// All times in ms.
const uint32_t xgzp6857d_bus_timeout_ms = 100;		// one bus operation, to issue or to land
const uint32_t xgzp6857d_conversion_ms = 5;			// before the first poll (ESPHome waits 20 without polling)
const uint32_t xgzp6857d_poll_ms = 2;				// between polls
const uint32_t xgzp6857d_phase_timeout_ms = 40;		// one conversion, polls included (Zephyr gives it 20)
const uint32_t xgzp6857d_request_poll_ms = 100;		// longest sleep while a startMeasurement() could arrive
const uint32_t xgzp6857d_error_backoff_ms = 100;	// in the error state before starting again

// The bus handle and device address belong to the transport and go to
// its constructor.
typedef struct xgzp6857d_param_t{
	uint16_t k;						// pressure counts per Pa, from the part's range (see above)
	uint32_t period_ms;				// start to start
}xgzp6857d_param_t;

template <typename TTransport>
class xgzp6857d : public SensorStateMachine<TTransport, xgzp6857d_state_t> {
	static_assert(std::is_base_of<ISensorTransport, TTransport>::value,
			"xgzp6857d<TTransport>: TTransport must derive from ISensorTransport");
	typedef SensorStateMachine<TTransport, xgzp6857d_state_t> base;
protected:
	using base::enter;
	using base::fail;
	using base::elapsed;
	using base::sleepRemaining;
	using base::issued;
	using base::landed;
	using base::errorCleared;
	using base::sleep;
	using base::nextPeriod;
	using base::_state;
	using base::last_update;
public:
	template <typename... TArgs>
	explicit xgzp6857d(const xgzp6857d_param_t &param, TArgs&&... transportArgs);
	virtual ~xgzp6857d() {}

	void main(uint32_t nowMs);
	void startMeasurement();		// ask for a reading now
	bool newData();					// true once after each reading
	float pressurePa() const { return _pressure; }		// gauge; NAN until the first reading, and after a failure
	float temperatureC() const { return _temperature; }	// the sensor's own; NAN likewise
	int32_t rawPressure() const { return _rawPressure; }
	uint32_t readings() const { return _readings; }

	// From the five data bytes as the chip sends them: pressure counts
	// (sign extended from 24 bits) and temperature counts. Public for tests.
	static int32_t pressureCounts(const uint8_t* d);
	static int16_t temperatureCounts(const uint8_t* d);

protected:
	void onFail() override { _pressure=NAN; _temperature=NAN; _newData=false; }

private:
	xgzp6857d_param_t _param;
	uint32_t _periodStart;
	uint32_t _phaseStart;			// when the conversion was started
	bool _startMeasurement;
	bool _newData;
	bool _first;
	float _pressure, _temperature;
	int32_t _rawPressure;
	uint32_t _readings;
	// The transport fills these in after main() has returned, so they
	// have to be members and not locals.
	uint8_t _sysConfig;
	uint8_t _cmd;
	uint8_t _data[XGZP6857D_DATA_LEN];
};

} /* namespace XGZP6857D */

// Member definitions. Templates have to be visible wherever they are
// used, so they are included here rather than compiled apart.
#include "../src/xgzp6857d.tpp"

#endif /* XGZP6857D_H_ */
