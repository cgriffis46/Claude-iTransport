/*
 * Bme680Loop.h
 *
 * Transports from the driver to a SimBme680, for the host tests:
 *   MockBus   a bare ISensorTransport whose transfers take a few polls (I2C numbering)
 *   LoopI2C   itransport's real I2CTransport with the HAL calls simulated
 *   LoopSPI   itransport's real SPITransport with the HAL calls simulated:
 *             the chip sees the bytes on the wire, read bit and all
 */
#ifndef BME680_LOOP_H_
#define BME680_LOOP_H_

#include "I2CTransport.h"
#include "SPITransport.h"
#include "SimBme680.h"

class MockBus : public ISensorTransport {
public:
	explicit MockBus(SimBme680& c) : chip(c) {}
	bool writeReg(uint8_t r, uint8_t v) override { return writeRegs(r, &v, 1); }
	bool writeRegs(uint8_t r, const uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		failed = !chip.i2cWrite(r, buf, len);
		busy = true; polls = 1; isRead = false;
		return true;
	}
	bool readRegs(uint8_t r, uint8_t* buf, uint8_t len) override {
		if (busy || chip.refuse) return false;
		busy = true; polls = 1; isRead = true; rr = r; dest = buf; n = len;
		return true;
	}
	bool writeBytes(const uint8_t*, uint8_t) override { return false; }	// not used by a register-addressed chip
	bool readBytes(uint8_t*, uint8_t) override { return false; }
	bool isBusy() const override {
		if (!busy) return false;
		if (chip.stuck) return true;
		if (polls > 0) { --polls; return true; }
		if (isRead) failed = !chip.i2cRead(rr, dest, n);
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return failed; }
	bool checkDevice() override { return chip.present; }
private:
	SimBme680& chip;
	mutable bool busy = false, failed = false; mutable int polls = 0;
	bool isRead = false; uint8_t rr = 0, n = 0; uint8_t* dest = nullptr;
};

static int g_i2cBus;	// stands in for &hi2c1
class LoopI2C : public I2CTransport {
public:
	explicit LoopI2C(SimBme680& c) : I2CTransport(&g_i2cBus, 0x77, nullptr), chip(c) {}
protected:
	bool halMemWrite(uint8_t reg, uint8_t* p, uint16_t size) override {
		const bool ok = chip.i2cWrite(reg, p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);	// what the I2C interrupt does
		return true;
	}
	bool halMemRead(uint8_t reg, uint8_t* p, uint16_t size) override {
		const bool ok = chip.i2cRead(reg, p, size);
		BusTransport::onTransferComplete(&g_i2cBus, !ok);
		return true;
	}
	bool halMasterTransmit(uint8_t*, uint16_t) override { return false; }
	bool halMasterReceive(uint8_t*, uint16_t) override { return false; }
	bool halIsDeviceReady(uint32_t, uint32_t) override { return chip.present; }
private:
	SimBme680& chip;
};

static int g_spiBus;	// stands in for &hspi1
class LoopSPI : public SPITransport {
public:
	explicit LoopSPI(SimBme680& c) : SPITransport(&g_spiBus, nullptr, 0, nullptr), chip(c) {}
protected:
	bool halTransmit(uint8_t* tx, uint16_t len) override {
		if (chip.present) chip.spi(tx, nullptr, len);
		BusTransport::onTransferComplete(&g_spiBus, false);	// SPI never knows
		return true;
	}
	bool halTransmitReceive(uint8_t* tx, uint8_t* rx, uint16_t len) override {
		if (chip.present) chip.spi(tx, rx, len);
		else for (uint16_t i = 0; i < len; ++i) rx[i] = 0xFF;
		BusTransport::onTransferComplete(&g_spiBus, false);
		return true;
	}
	void halCsLow() override {}
	void halCsHigh() override {}
private:
	SimBme680& chip;
};

#endif
