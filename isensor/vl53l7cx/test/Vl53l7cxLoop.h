/*
 * Vl53l7cxLoop.h
 *
 * itransport's real I2cBlockTransport with the HAL calls simulated, to a
 * SimVl53l8cx made a VL53L7CX (asL7()), for the host tests. Each HAL call
 * lands at once (onTransferComplete() from inside it, as an interrupt
 * that came straight away would), or, with `defer`, at the next YieldTick
 * or the next poll of isBusy() after `defer` polls.
 */
#ifndef VL53L7CX_LOOP_H_
#define VL53L7CX_LOOP_H_

#include <string.h>
#include <vector>
#include "I2cBlockTransport.h"
#include "Vl53l7cxBuffers.h"
#include "SimVl53l8cx.h"
#include "vl53lmz.h"

static int g_i2cBus;	// stands in for &hi2c1

// What the HAL was asked (the driver's transport isn't reachable from
// outside it, so the test sets and reads these).
struct LoopI2cStats {
	bool refuse = false;			// the HAL refuses every call (HAL_BUSY)
	bool nack = false;				// every transfer ends in an error
	int calls = 0, memWrites = 0, indexWrites = 0, reads = 0;
	size_t largest = 0;
	uint8_t lastAddr = 0;			// the 8-bit address the HAL was given
};
static LoopI2cStats g_i2c;

class LoopI2c : public I2cBlockTransport {
public:
	explicit LoopI2c(SimVl53l8cx& c) : I2cBlockTransport(&g_i2cBus, 0x29, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint16_t index, uint8_t indexLen, uint8_t* p, uint16_t n) override {
		if (g_i2c.refuse) return false;
		++g_i2c.calls; ++g_i2c.memWrites; g_i2c.lastAddr = devAddr8bit_;
		if (n > g_i2c.largest) g_i2c.largest = n;
		std::vector<uint8_t> b;
		if (indexLen == 2) b.push_back((uint8_t)(index >> 8));
		b.push_back((uint8_t)index);
		b.insert(b.end(), p, p + n);
		const bool ok = indexLen == 2 && chip.i2cWrite(b.data(), (uint32_t)b.size());
		done(!ok);
		return true;
	}
	bool halMasterTransmit(uint8_t* p, uint16_t n) override {
		if (g_i2c.refuse) return false;
		++g_i2c.calls; ++g_i2c.indexWrites; g_i2c.lastAddr = devAddr8bit_;
		done(!chip.i2cWrite(p, n));
		return true;
	}
	bool halMasterReceive(uint8_t* p, uint16_t n) override {
		if (g_i2c.refuse) return false;
		++g_i2c.calls; ++g_i2c.reads;
		if (n > g_i2c.largest) g_i2c.largest = n;
		done(!chip.i2cRead(p, n));
		return true;
	}
private:
	void done(bool failed) { BusTransport::onTransferComplete(&g_i2cBus, failed || g_i2c.nack); }
	SimVl53l8cx& chip;
};

struct SimPins7 : VL53::iVl53l8cxPins {
	explicit SimPins7(SimVl53l8cx& c) : chip(c) {}
	void lpn(bool high) override { chip.lpn(high); if (!high) ++cycles; }
	int cycles = 0;
	SimVl53l8cx& chip;
};

// A VL53L7CX: the simulator with ST's L7CX firmware.
struct SimVl53l7cx : SimVl53l8cx {
	SimVl53l7cx() { asL7(VL53L7CX_FIRMWARE); }
};

#endif
