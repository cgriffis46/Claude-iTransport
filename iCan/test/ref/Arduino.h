// Stand-in Arduino.h for running autowp's arduino-mcp2515 (MIT) against
// the simulated MCP2515 (mcp2515_ref_test). Chip-select on pin
// kRefCsPin goes to g_refChip; delay() and millis() move the simulated
// chip's clock.
#pragma once
#include <stdint.h>
#include <string.h>
#include "SimMcp2515.h"

#define OUTPUT 1
#define HIGH 1
#define LOW 0
#define MSBFIRST 1
#define SPI_MODE0 0

static const uint8_t kRefCsPin = 10;
inline sim::Mcp2515* g_refChip = nullptr;
inline unsigned long g_refMillis = 0;

inline void pinMode(uint8_t, uint8_t) {}
inline void digitalWrite(uint8_t pin, uint8_t v) {
	if (pin != kRefCsPin || g_refChip == nullptr) return;
	if (v == LOW) g_refChip->select(); else g_refChip->deselect();
}
inline void delay(unsigned long ms) { g_refMillis += ms; if (g_refChip) g_refChip->nowUs += ms * 1000ull; }
// Each call moves time on 1 ms, so the library's waits always end.
inline unsigned long millis() { if (g_refChip) g_refChip->nowUs += 1000; return g_refMillis++; }
