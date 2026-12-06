/*
 * hts221.h
 *
 *  ST HTS221 humidity and temperature sensor, I2C (7 bit address 0x5F),
 *  non-blocking state machine. The B-L475E-IOT01A has one on I2C2.
 *
 *  The bus is chosen by the template argument. hts221<TTransport>
 *  inherits from TTransport, which must be an ISensorTransport
 *  (itransport/inc/ISensorTransport.h):
 *
 *      hts221<Stm32HalI2CTransport> rh(param, &hi2c2, HTS221_I2C_ADDR, i2c2Mutex);
 *
 *  Everything after param goes to the transport's own constructor.
 *  This file includes no HAL and no RTOS header.
 *
 *  Call main(now) every pass of the loop. Each register access is one
 *  state that issues it and one that waits for it to land; a state with
 *  nothing to do calls sleep(), an empty stub here (xhts221.h sleeps
 *  with osDelay()).
 *
 *  What it does, as ST's driver (stm32-hts221 V3.x, HTS221_Init() then
 *  HTS221_HUM_Enable()/HTS221_TEMP_Enable()):
 *    - WHO_AM_I (0x0F) must read 0xBC;
 *    - the 16 calibration bytes 0x30..0x3F in one read;
 *    - CTRL_REG1 (0x20) written 0 (powered down), then PD | BDU | ODR
 *      (continuous at 1, 7 or 12.5 Hz). Written whole, never read back
 *      and modified (ST's code does read-modify-writes from the reset
 *      value 0, which comes to the same). AV_CONF is left as it resets;
 *    - every param.period_ms (start to start) STATUS (0x27); when both
 *      T_DA and H_DA are set, HUMIDITY_OUT and TEMP_OUT (0x28..0x2B) in
 *      one read. Not ready yet: STATUS again after a tenth of a period
 *      (10 ms at least), and the next period counted from the result,
 *      so the looks follow the chip's own clock.
 *      Nothing new for stale_ms (three periods or three output periods,
 *      whichever is longer, + 500 ms): the chip lost its settings (a
 *      power cut) or stopped, so it fails and starts again.
 *  Reads of more than one byte set bit 7 of the register address (ST's
 *  ReadRegWrap: the HTS221's I2C auto-increment); every read here does,
 *  as ST's does, single bytes too.
 *
 *  The conversion is ST's Linear_Interpolation() in float, expression for
 *  expression:
 *      ((y1 - y0) * x + (x1 * y0 - x0 * y1)) / (x1 - x0)
 *  humidity between (H0_T0_OUT, H0_rH_x2 / 2) and (H1_T0_OUT, H1_rH_x2 / 2)
 *  clamped to 0..100 %; temperature between (T0_OUT, T0_degC) and
 *  (T1_OUT, T1_degC), the degrees 10 bit values / 8 with their top two
 *  bits in 0x35 (T0 bits 1:0, T1 bits 3:2). Not clamped (ST doesn't).
 *  A calibration with x0 == x1 would divide by zero: refused (fails).
 *
 *  Where the numbers come from: ST's hts221-pid (hts221_reg.c/.h V2.3.2)
 *  and stm32-hts221 (hts221.c), BSD-3. The datasheet wasn't read. Run
 *  against ST's own driver on the same simulated chip
 *  (test/hts221_ref_test.cpp, with -DHTS221_REF_DIR).
 *
 *  The sensor on a board reads the board's air: on the B-L475E-IOT01A it
 *  sits a few cm from the MCU and radio, so expect it warm and its
 *  relative humidity low compared with the room.
 */

#ifndef HTS221_H_
#define HTS221_H_

#include <stdint.h>
#include <math.h>
#include <type_traits>
#include <utility>
#include "ISensorTransport.h"
#include "SensorStateMachine.h"
#include "Thermometer.h"
#include "Hygrometer.h"

namespace HTS221 {

#define HTS221_I2C_ADDR 0x5F		// 7 bit (ST's 0xBF/0xBE are the 8 bit forms)
#define HTS221_WHO_AM_I_VALUE 0xBC
#define HTS221_AUTO_INCREMENT 0x80	// bit 7 of the register address: I2C multi-byte

typedef enum hts221_register_t{
	hts221_who_am_i = 0x0F,
	hts221_av_conf = 0x10,
	hts221_ctrl_reg1 = 0x20,
	hts221_ctrl_reg2 = 0x21,
	hts221_ctrl_reg3 = 0x22,
	hts221_status = 0x27,
	hts221_humidity_out_l = 0x28,	// 0x28..0x29 humidity, 0x2A..0x2B temperature, int16 LE
	hts221_calib = 0x30				// 0x30..0x3F
}hts221_register_t;

#define HTS221_CTRL1_PD   0x80
#define HTS221_CTRL1_BDU  0x04
#define HTS221_STATUS_T_DA 0x01
#define HTS221_STATUS_H_DA 0x02
#define HTS221_CALIB_LEN 16
#define HTS221_DATA_LEN 4

// CTRL_REG1's ODR bits. One-shot (0) is not offered.
typedef enum hts221_odr_t{
	hts221_odr_1hz = 1,
	hts221_odr_7hz = 2,
	hts221_odr_12hz5 = 3
}hts221_odr_t;

typedef enum hts221_state_t{
	hts221_init_state,
	hts221_id_state,
	hts221_wait_id_state,
	hts221_calib_state,
	hts221_wait_calib_state,
	hts221_off_state,				// CTRL_REG1 = 0
	hts221_wait_off_state,
	hts221_on_state,				// CTRL_REG1 = PD | BDU | ODR
	hts221_wait_on_state,
	hts221_done_state,				// between looks
	hts221_status_state,
	hts221_wait_status_state,
	hts221_read_state,
	hts221_wait_read_state,
	hts221_error_state
}hts221_state_t;

// All times in ms.
const uint32_t hts221_bus_timeout_ms = 100;
const uint32_t hts221_request_poll_ms = 100;		// longest sleep while a startMeasurement() could arrive
const uint32_t hts221_error_backoff_ms = 100;
const uint32_t hts221_stale_extra_ms = 500;

typedef struct hts221_param_t{
	hts221_odr_t odr;				// the chip's own rate
	uint32_t period_ms;				// how often to look, start to start (1000 with odr_1hz)
}hts221_param_t;

// The calibration as ST's driver reads it, in the float values its
// Linear_Interpolation() takes. Public for tests.
typedef struct hts221_calib_t{
	float h_x0, h_y0, h_x1, h_y1;	// humidity: counts, %RH
	float t_x0, t_y0, t_x1, t_y1;	// temperature: counts, degrees C
}hts221_calib_t;

template <typename TTransport>
class hts221 : public SensorStateMachine<TTransport, hts221_state_t>,
               public Thermometer, public Hygrometer {
	static_assert(std::is_base_of<ISensorTransport, TTransport>::value,
			"hts221<TTransport>: TTransport must derive from ISensorTransport");
	typedef SensorStateMachine<TTransport, hts221_state_t> base;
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
public:
	template <typename... TArgs>
	explicit hts221(const hts221_param_t &param, TArgs&&... transportArgs);
	virtual ~hts221() {}

	void main(uint32_t nowMs);
	void startMeasurement();		// look now (the chip's newest result)
	bool newData();					// true once after each reading

	float getTemperature() const override { return _temperature; }	// degrees C, NAN until the first reading and after a failure
	float getHumidity() const override { return _humidity; }		// %RH 0..100, NAN likewise
	int16_t rawHumidity() const { return _rawH; }
	int16_t rawTemperature() const { return _rawT; }
	const hts221_calib_t& calibration() const { return _cal; }
	uint32_t readings() const { return _readings; }
	bool failed() const { return _state==hts221_error_state; }	// waiting to start again
	uint32_t staleRestarts() const { return _staleRestarts; }
	uint32_t staleMs() const;

	// From the 16 bytes at 0x30..0x3F; false if either line is flat. Public for tests.
	static bool decodeCalibration(const uint8_t* c, hts221_calib_t& out);
	static float interpolate(float x0, float y0, float x1, float y1, float x);
	static float humidityFrom(const hts221_calib_t& c, int16_t raw);
	static float temperatureFrom(const hts221_calib_t& c, int16_t raw);
	static uint8_t ctrlReg1(hts221_odr_t odr) { return (uint8_t)(HTS221_CTRL1_PD|HTS221_CTRL1_BDU|((uint8_t)odr&0x03)); }

protected:
	void onFail() override { _humidity=NAN; _temperature=NAN; _newData=false; }

private:
	uint32_t retryMs() const { const uint32_t r=_param.period_ms/10; return r<10?10:r; }

	hts221_param_t _param;
	hts221_calib_t _cal;
	uint32_t _nextLook;				// when to read STATUS next (a period's start, or a second look)
	uint32_t _lastNew;				// the last reading, or the chip switched on
	bool _startMeasurement;
	bool _retried;					// this period's first STATUS found nothing
	bool _newData;
	bool _first;
	float _humidity, _temperature;
	int16_t _rawH, _rawT;
	uint32_t _readings, _staleRestarts;
	// Filled by the transport after main() returns: members, not locals.
	uint8_t _id;
	uint8_t _status;
	uint8_t _calib[HTS221_CALIB_LEN];
	uint8_t _data[HTS221_DATA_LEN];
};

} /* namespace HTS221 */

#include "../src/hts221.tpp"

#endif /* HTS221_H_ */
