/*
 * hmi.h — the bring-up's display and sensor on I2C1 (PA9 SCL [D1], PA10
 * SDA [D0]): an SSD1306 128x64 OLED and an LPS35HW, with the HMI from
 * hmi/bringup.json on the OLED. No buttons: the home screen only.
 *
 * Built when BRINGUP_HMI is 1 (not with BRINGUP_WIFI: the ESP-AT module
 * has USART1 on the same pins).
 */
#ifndef BRINGUP_HMI_H
#define BRINGUP_HMI_H

#include <stdint.h>

/* What the network side shows. NAN / -1 where there is nothing. */
typedef struct {
	int link;            /* 1 up, 0 down, -1 no interface */
	float rssi;          /* dBm; NAN when not Wi-Fi or not joined */
	uint8_t ip[4];       /* 0.0.0.0: no address */
	int32_t connections;
	int32_t heapFree;
	uint64_t unixMs;     /* 0: time not set */
	uint32_t upMs;
} hmi_status_t;

/* Scans I2C1, logs what answers, starts the sensor thread, the GUI task
 * and its ticker. From a thread, after the kernel has started. */
void hmi_start(void);

/* Hands the HMI the network side's figures, and logs changes in the
 * display's and the sensor's health. From the bring-up loop. */
void hmi_update(const hmi_status_t *s);

#endif /* BRINGUP_HMI_H */
