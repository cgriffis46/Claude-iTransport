/*
 * Vl53l0xLoop.h
 *
 * Transports from the driver to a SimVl53l0x, for the host tests:
 *   MockBus   a bare ISensorTransport whose transfers take a few polls
 *   LoopI2C   itransport's real I2CTransport with the HAL calls simulated
 */
#ifndef VL53L0X_LOOP_H_
#define VL53L0X_LOOP_H_

#include <string.h>
#include "I2CTransport.h"
#include "SimVl53l0x.h"

class MockBus : public ISensorTransport {
public:
	explicit MockBus(SimVl53l0x& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		copy[0] = r; memcpy(copy + 1, buf, len);	// copied, as the interface promises
		n = (uint8_t)(len + 1); isRead = false; busy = true; polls = 1;
		return true;
	}
	bool readRegs(uint8_t r, uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		rr = r; dest = buf; n = len; isRead = true; busy = true; polls = 1;
		return true;
	}
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		if (isRead) failed = !(chip.i2cWrite(&rr, 1) && chip.i2cRead(dest, n));
		else failed = !chip.i2cWrite(copy, n);
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
private:
	SimVl53l0x& chip;
	mutable bool busy = false, failed = false; mutable int polls = 0;
	bool isRead = false; uint8_t rr = 0, n = 0; uint8_t* dest = nullptr;
	uint8_t copy[kMaxWriteLen + 1];
};

static int g_i2cBus;	// stands in for &hi2c1
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(SimVl53l0x& c) : I2CTransport(&g_i2cBus, 0x29, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.refuse) return false;
		if (chip.stuck) return true;					// started, never finishes
		uint8_t b[64]; b[0] = reg; memcpy(b + 1, p, size);
		const bool ok = chip.i2cWrite(b, (uint16_t)(size + 1));
		BusTransport::onTransferComplete(&g_i2cBus, !ok);	// what the I2C interrupt does
		return true;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t size) override {
		if (chip.refuse) return false;
		if (chip.stuck) return true;
		const bool ok = chip.i2cWrite(&reg, 1) && chip.i2cRead(p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);
		return true;
	}
	bool halMasterTransmit(uint8_t*, uint16_t) override { return false; }
	bool halMasterReceive(uint8_t*, uint16_t) override { return false; }
	bool halIsDeviceReady(uint32_t, uint32_t) override { return chip.present; }
private:
	SimVl53l0x& chip;
};

#endif
