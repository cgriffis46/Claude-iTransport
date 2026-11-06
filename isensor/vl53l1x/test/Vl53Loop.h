/*
 * Vl53Loop.h
 *
 * Transports from the driver to a SimVl53l1x, for the host tests:
 *   MockBus   a bare ISensorTransport whose transfers take a few polls
 *   LoopI2C   itransport's real I2CTransport with the HAL calls simulated
 * The chip is reached only through writeBytes()/readBytes() (16-bit
 * register addresses); the 8-bit register calls are refused.
 */
#ifndef VL53_LOOP_H_
#define VL53_LOOP_H_

#include <string.h>
#include "I2CTransport.h"
#include "SimVl53l1x.h"

class MockBus : public ISensorTransport {
public:
	explicit MockBus(SimVl53l1x& c) : chip(c) {}
	bool writeReg(uint8_t, uint8_t) override { ++wrongCalls; return false; }
	bool writeRegs(uint8_t, const uint8_t*, uint8_t) override { ++wrongCalls; return false; }
	bool readRegs(uint8_t, uint8_t*, uint8_t) override { ++wrongCalls; return false; }
	bool writeBytes(const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		if (len > kMaxWriteLen) { ++wrongCalls; return false; }
		memcpy(copy, buf, len);	// copied, as the interface promises
		n = len; isRead = false; busy = true; polls = 1;
		return true;
	}
	bool readBytes(uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		dest = buf; n = len; isRead = true; busy = true; polls = 1;
		return true;
	}
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		failed = isRead ? !chip.i2cRead(dest, n) : !chip.i2cWrite(copy, n);
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
	int wrongCalls = 0;
private:
	SimVl53l1x& chip;
	mutable bool busy = false, failed = false; mutable int polls = 0;
	bool isRead = false; uint8_t n = 0; uint8_t* dest = nullptr;
	uint8_t copy[kMaxWriteLen + 2];
};

static int g_i2cBus;	// stands in for &hi2c1
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(SimVl53l1x& c) : I2CTransport(&g_i2cBus, 0x29, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t, uint8_t*, uint16_t) override { return false; }
	bool halMemRead(uint8_t, uint8_t*, uint16_t) override { return false; }
	bool halMasterTransmit(uint8_t* p, uint16_t size) override {
		if (chip.refuse) return false;
		if (chip.stuck) return true;					// started, never finishes
		const bool ok = chip.i2cWrite(p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);	// what the I2C interrupt does
		return true;
	}
	bool halMasterReceive(uint8_t* p, uint16_t size) override {
		if (chip.refuse) return false;
		if (chip.stuck) return true;
		const bool ok = chip.i2cRead(p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);
		return true;
	}
	bool halIsDeviceReady(uint32_t, uint32_t) override { return chip.present; }
private:
	SimVl53l1x& chip;
};

#endif
