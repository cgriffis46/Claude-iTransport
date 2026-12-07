/*
 * sensors.h — the board's HTS221 and LPS22HB on I2C2 (sensors.cpp).
 */
#ifndef BRINGUP_SENSORS_H
#define BRINGUP_SENSORS_H

#include <stdint.h>

/* I2C2 and a thread running both drivers; logs what it found. */
void sensors_start();

/* The latest readings (NAN until the first, and after a sensor stops
 * answering for SENSOR_STALE_MS). Each field read whole. */
struct SensorValues {
	float tempC;          /* HTS221 */
	float humidityPct;    /* HTS221 */
	float pressureHpa;    /* LPS22HB */
	float lpsTempC;       /* LPS22HB's own temperature */
	bool htsOk, lpsOk;    /* a reading within SENSOR_STALE_MS */
	uint32_t htsReadings, lpsReadings;
};
SensorValues sensors_values();
void sensors_stats();

#endif /* BRINGUP_SENSORS_H */
