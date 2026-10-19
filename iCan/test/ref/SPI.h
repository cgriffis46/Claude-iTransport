// Stand-in SPI.h: SPIClass::transfer() is a byte to and from g_refChip.
#pragma once
#include "Arduino.h"

struct SPISettings { SPISettings(uint32_t, uint8_t, uint8_t) {} };
class SPIClass {
public:
	void begin() {}
	void beginTransaction(SPISettings) {}
	void endTransaction() {}
	uint8_t transfer(uint8_t b) { return g_refChip ? g_refChip->xfer(b) : 0xFF; }
};
inline SPIClass SPI;
