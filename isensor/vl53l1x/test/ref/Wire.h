/*
 * Stand-in for Wire.h (TwoWire) over a simulated chip (the ref tests): a
 * transmission is sent to the chip at endTransmission(), a requestFrom()
 * reads it. A repeated start (endTransmission(false)) is a write like any
 * other here.
 */
#ifndef REF_WIRE_H_
#define REF_WIRE_H_

#include <stdint.h>
#include <stddef.h>
#include <vector>
#include "Arduino.h"

bool refI2cWrite(const uint8_t* buf, uint16_t len);
bool refI2cRead(uint8_t* buf, uint16_t len);

class TwoWire {
public:
	void begin() {}
	void end() {}
	void beginTransmission(uint8_t) { tx.clear(); }
	size_t write(uint8_t b) { tx.push_back(b); return 1; }
	size_t write(const uint8_t* p, size_t n) { tx.insert(tx.end(), p, p + n); return n; }
	uint8_t endTransmission(bool = true) { return refI2cWrite(tx.data(), (uint16_t)tx.size()) ? 0 : 2; }
	template <typename A, typename N> uint8_t requestFrom(A, N n) {
		rx.assign((size_t)n, 0); pos = 0;
		if (!refI2cRead(rx.data(), (uint16_t)n)) rx.clear();
		return (uint8_t)rx.size();
	}
	int available() { return (int)(rx.size() - pos); }
	int read() { return pos < rx.size() ? rx[pos++] : -1; }
private:
	std::vector<uint8_t> tx, rx;
	size_t pos = 0;
};

extern TwoWire Wire;	// the test defines it

#endif
