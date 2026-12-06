#pragma once
#include <stdint.h>

// The bus to an Inventek eS-WiFi module (ISM43362 and its family) in SPI
// mode, as the module's CMD/DATA protocol needs it. No RTOS, no HAL: the
// platform implements it (hw/stm32's Stm32EsWifiSpiBus on the
// B-L475E-IOT01A's SPI3), the tests simulate it (test/sim/SimIsm43362.h).
//
// The protocol, as ST's es_wifi_io.c and Zephyr's eswifi_bus_spi.c both
// do it (Inventek's own document could not be read here):
//   1. the module raises CMD/DATA READY: it takes a command;
//   2. the host lowers chip-select, clocks the command out (padded with
//      0x0A to an even length), raises chip-select;
//   3. the module drops READY while it works, then raises it again: the
//      answer is ready;
//   4. the host lowers chip-select and reads 16-bit words while READY is
//      high, then raises chip-select. Answers are padded with 0x15.
//
// The SPI runs 16-bit words, mode 0, MSB first (ST: 10 MHz, "up to 20").
// Bytes here are in memory order on a little-endian MCU, as both ST's and
// Zephyr's drivers hand them to a 16-bit SPI: the first character of a
// text is a word's low byte. An 8-bit SPI would have to swap each pair
// (an inference from the 16-bit framing, not checked on a module).
//
// Every begin...() only starts a transfer; busy() says when it ends.
// Threading: everything but the wake hook runs on the driver's thread.
class iEsWifiBus {
public:
	virtual ~iEsWifiBus() = default;

	// CMD/DATA READY, as it is now (true: high).
	virtual bool esReady() const = 0;

	// READY's rising edges counted since start (its interrupt counts them).
	// The driver notes the count before a command and waits for it to move:
	// READY's level alone can't tell "not dropped yet" from "back again".
	virtual uint32_t esReadyRises() const = 0;

	// The module's reset line: asserted holds it in reset (RSTN low). The
	// implementation also drives WAKEUP to its running level whenever it
	// isn't asserted (ST drives it low on the B-L475E-IOT01A, Zephyr high:
	// Stm32EsWifiSpiBus's wakeHigh).
	virtual void esReset(bool asserted) = 0;

	// One chip-select window: len bytes (even) clocked out.
	virtual bool esBeginWrite(const uint8_t* data, uint16_t len) = 0;

	// One chip-select window: words read into buf while READY stays high,
	// at most max bytes (even). If READY is still high at max, the rest is
	// clocked out and dropped (esReadTruncated()), never left half read.
	// A read that never sees READY fall ends failed after the
	// implementation's own limit (a module "stuffing forever", in ST's words).
	virtual bool esBeginRead(uint8_t* buf, uint16_t max) = 0;

	virtual bool esBusy() const = 0;
	virtual bool esFailed() const = 0;         // the last transfer failed
	virtual uint16_t esReadLength() const = 0; // bytes in buf after the last read
	virtual bool esReadTruncated() const = 0;

	// Called from interrupts: a transfer ended, or READY rose. The driver
	// sets it to wake its thread.
	virtual void esSetWake(void (*fn)(void* ctx), void* ctx) = 0;
};
