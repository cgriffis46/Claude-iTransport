/*
 * hmi.cpp — the OLED, the LPS35HW and the HMI on I2C1. See hmi.h.
 *
 *   SSD1306 128x64 (I2C, 0x3C or 0x3D)   LPS35HW (I2C, 0x5D; 0x5C with SDO low)
 *   SCL -> PA9  [D1]                     SCL -> PA9  [D1]
 *   SDA -> PA10 [D0]                     SDA -> PA10 [D0]
 *   VCC 3.3 V, GND                       VIN 3.3 V, GND
 *
 * The bus needs pull-ups: Adafruit's breakouts have them; bare modules may
 * not. Threads: the sensor's (it owns the LPS35HW), the GUI task (it owns
 * the OLED and reads the tags) and xGuiTicker's refreshes. The bring-up
 * loop writes the network figures into the tags; each is 32 bits or less,
 * read whole by the GUI task.
 */

#include "hmi.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "log.h"
#include "Stm32HalI2CTransport.h"
#include "xlps35hw.h"
#include "xssd1306.h"
#include "xGui.h"
#include "xHmi.h"
#include "xTagTable.h"
#include "bringup_hmi.h"

using namespace idisplay;

namespace {

// ---- the tags (hmi/bringup.json names them) ----
float t_press = NAN, t_temp = NAN;		// hPa, degrees C
bool t_link = false;
float t_rssi = NAN;
float t_ip[4] = {NAN, NAN, NAN, NAN};
int32_t t_conns = 0, t_heap = 0;
int32_t t_time = -1;					// seconds since midnight UTC; -1: not set (dashes)
int32_t t_up = 0;						// seconds since start (shown modulo a day)

const xTagTable::Entry kTags[] = {
	xTagTable::var("lps.press", t_press),
	xTagTable::var("lps.temp", t_temp),
	xTagTable::var("net.link", t_link),
	xTagTable::var("net.rssi", t_rssi),
	xTagTable::var("net.ip0", t_ip[0]),
	xTagTable::var("net.ip1", t_ip[1]),
	xTagTable::var("net.ip2", t_ip[2]),
	xTagTable::var("net.ip3", t_ip[3]),
	xTagTable::var("net.conns", t_conns),
	xTagTable::var("sys.heap", t_heap),
	xTagTable::var("sys.time", t_time),
	xTagTable::var("sys.up", t_up),
};

// ---- I2C1 and its devices ----
typedef LPS35HW::xlps35hw<Stm32HalI2CTransport> Lps;
typedef SSD1306::xssd1306<Stm32HalI2CTransport, 64> Oled;

Lps *g_lps = nullptr;
Oled *g_oled = nullptr;
volatile uint32_t g_readings = 0;		// sensor readings so far
volatile uint32_t g_lastReading = 0;	// tick of the last one

// Health as the bring-up loop last logged it.
bool g_sensorOk = false;
bool g_oledOn = false;
uint32_t g_sensorSaid = 0;

// Every address that ACKs, 0x08..0x77, before any driver uses the bus
// (blocking HAL calls, a 2 ms timeout each). Returns a bit per address.
void scanBus(uint8_t found[16]) {
	memset(found, 0, 16);
	char line[100];
	int n = 0;
	for (uint8_t a = 0x08; a <= 0x77; ++a) {
		if (HAL_I2C_IsDeviceReady(&hi2c1, static_cast<uint16_t>(a << 1), 1, 2) == HAL_OK) {
			found[a / 8] |= static_cast<uint8_t>(1u << (a % 8));
			if (n < static_cast<int>(sizeof line) - 6) n += snprintf(line + n, sizeof line - n, " 0x%02X", a);
		}
	}
	line[n] = 0;
	log_printf("[i2c] I2C1 (SCL PA9 [D1], SDA PA10 [D0]):%s", n ? line : " nothing answers: wiring, 3.3 V, pull-ups?");
}

bool has(const uint8_t found[16], uint8_t a) { return (found[a / 8] >> (a % 8)) & 1; }

void sensorThread(void *arg) {
	Lps &s = *static_cast<Lps *>(arg);
	for (;;) {
		s.main(osKernelGetTickCount());
		if (s.newData()) {
			float t, p;
			s.tempPressure(&t, &p);
			t_temp = t;
			t_press = p;
			g_lastReading = osKernelGetTickCount();
			g_readings = g_readings + 1;
		}
		osDelay(1);
	}
}

// v to one decimal, for a log without printf's floats (nano.specs).
void tenths(float v, long &whole, unsigned &frac, const char *&sign) {
	const long t = lroundf(fabsf(v) * 10.0f);
	whole = t / 10;
	frac = static_cast<unsigned>(t % 10);
	sign = v < 0 && t != 0 ? "-" : "";
}

} // namespace

void hmi_start(void) {
	uint8_t found[16];
	scanBus(found);
	if (!has(found, LPS35HW_ADDR)) {
		log_printf("[lps] nothing at 0x%02X%s; the driver keeps trying", LPS35HW_ADDR,
		           has(found, 0x5C) ? " (0x5C answers: SDO is low, this build expects 0x5D)" : "");
	}
	uint8_t oledAddr = SSD1306_I2C_ADDR;
	if (!has(found, oledAddr) && has(found, 0x3D)) oledAddr = 0x3D;
	if (!has(found, oledAddr)) log_printf("[oled] nothing at 0x3C or 0x3D; the driver keeps trying");

	static osMutexId_t i2cMutex = osMutexNew(nullptr);
	if (i2cMutex == nullptr) {
		log_printf("[hmi] no mutex: FreeRTOS heap too small");
		return;
	}

	// One-shot measurements every second, no FIFO, no interrupt pin.
	static const LPS35HW::lps35hw_param_t lpsParam = [] {
		LPS35HW::lps35hw_param_t p = {};
		p.odr = LPS35HW::lps35hw_odr_0hz;
		p.fifo_mode = LPS35HW::fifo_bypass_mode;
		return p;
	}();
	static Lps lps(lpsParam, &hi2c1, static_cast<uint8_t>(LPS35HW_ADDR), i2cMutex);
	g_lps = &lps;
	osThreadAttr_t a = {};
	a.name = "lps";
	a.stack_size = 768;
	a.priority = osPriorityBelowNormal;
	if (osThreadNew(sensorThread, &lps, &a) == nullptr) log_printf("[lps] no thread: FreeRTOS heap too small");

	static Oled oled(SSD1306::ssd1306_default_param(64), &hi2c1, oledAddr, i2cMutex);
	g_oled = &oled;
	static xTagTable tags(kTags, sizeof kTags / sizeof kTags[0]);
	static xHmi hmi(bringup_hmi, tags);
	static xGui gui(oled, hmi);
	static xGuiTicker ticker(gui, bringup_hmi.refreshMs);
	if (!gui.start("gui", 1536, osPriorityBelowNormal) || !ticker.start()) {
		log_printf("[hmi] the GUI task or its ticker didn't start: FreeRTOS heap too small");
		return;
	}
	log_printf("[hmi] SSD1306 128x64 at 0x%02X, LPS35HW at 0x%02X, HMI \"bringup\" refreshed every %lu ms", oledAddr,
	           LPS35HW_ADDR, static_cast<unsigned long>(bringup_hmi.refreshMs));
}

void hmi_update(const hmi_status_t *s) {
	t_link = s->link > 0;
	t_rssi = s->rssi;
	const bool ip = s->ip[0] | s->ip[1] | s->ip[2] | s->ip[3];
	for (int i = 0; i < 4; ++i) t_ip[i] = ip ? s->ip[i] : NAN;
	t_conns = s->connections;
	t_heap = s->heapFree;
	t_time = s->unixMs ? static_cast<int32_t>((s->unixMs / 1000) % 86400) : -1;
	t_up = static_cast<int32_t>(s->upMs / 1000);

	if (g_oled != nullptr) {
		const bool on = g_oled->initialized() && !g_oled->failed();
		if (on != g_oledOn) {
			g_oledOn = on;
			log_printf(on ? "[oled] on" : "[oled] not answering; the driver retries");
		}
	}
	if (g_lps != nullptr) {
		const uint32_t now = osKernelGetTickCount();
		const uint32_t n = g_readings;
		const bool ok = n != 0 && now - g_lastReading < 5000;
		if (ok != g_sensorOk) {
			g_sensorOk = ok;
			if (ok) {
				long pw, tw;
				unsigned pf, tf;
				const char *ps, *ts;
				tenths(t_press, pw, pf, ps);
				tenths(t_temp, tw, tf, ts);
				log_printf("[lps] %s%ld.%u hPa, %s%ld.%u C", ps, pw, pf, ts, tw, tf);
			} else if (n != 0) {
				log_printf("[lps] no reading for 5 s (state %d); the driver retries", static_cast<int>(g_lps->state()));
			}
		} else if (!ok && n == 0 && now - g_sensorSaid >= 10000 && now >= 10000) {
			g_sensorSaid = now;
			log_printf("[lps] no reading yet (state %d)", static_cast<int>(g_lps->state()));
		}
	}
}
