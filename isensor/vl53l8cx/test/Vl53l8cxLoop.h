/*
 * Vl53l8cxLoop.h
 *
 * Transports from the driver to a SimVl53l8cx, for the host tests:
 *   BlockBus  a bare iBlockTransport whose transfers take a poll or two
 *   LoopSpi   itransport's real SpiBlockTransport with the HAL calls simulated
 * and the board's LPn pin.
 */
#ifndef VL53L8CX_LOOP_H_
#define VL53L8CX_LOOP_H_

#include <string.h>
#include "SpiBlockTransport.h"
#include "SimVl53l8cx.h"

class BlockBus : public iBlockTransport {
public:
	explicit BlockBus(SimVl53l8cx& c) : chip(c) {}
	bool beginWrite(const uint8_t* h, uint8_t hl, const uint8_t* d, size_t n) override { return start(h, hl, const_cast<uint8_t*>(d), n, false); }
	bool beginRead(const uint8_t* h, uint8_t hl, uint8_t* d, size_t n) override { return start(h, hl, d, n, true); }
	bool isBusy() const override {
		if (!busy) return false;
		if (stuck) return true;
		if (polls > 0) { --polls; return true; }
		chip.select();
		for (uint8_t i = 0; i < hl_; ++i) chip.xfer(hdr[i]);
		for (size_t i = 0; i < n_; ++i) { if (read_) d_[i] = chip.xfer(0x00); else chip.xfer(d_[i]); }
		chip.deselect();
		busy = false;
		return false;
	}
	bool lastOpFailed() const override { return false; }	// SPI has no ACK
	bool stuck = false, refuse = false;
	size_t largest = 0;
private:
	bool start(const uint8_t* h, uint8_t hl, uint8_t* d, size_t n, bool rd) {
		if (busy || refuse || hl > kMaxHeaderLen || n > kMaxDataLen) return false;
		memcpy(hdr, h, hl); hl_ = hl; d_ = d; n_ = n; read_ = rd; busy = true; polls = 1;
		if (n > largest) largest = n;
		return true;
	}
	SimVl53l8cx& chip;
	mutable bool busy = false; mutable int polls = 0;
	uint8_t hdr[kMaxHeaderLen]; uint8_t hl_ = 0; uint8_t* d_ = nullptr; size_t n_ = 0; bool read_ = false;
};

static int g_spiBus;	// stands in for &hspi1
class LoopSpi : public SpiBlockTransport {
public:
	explicit LoopSpi(SimVl53l8cx& c) : SpiBlockTransport(&g_spiBus, nullptr, 0, nullptr), chip(c) {}
protected:
	bool halTransmit(uint8_t* tx, uint16_t n) override {
		for (uint16_t i = 0; i < n; ++i) chip.xfer(tx[i]);
		BusTransport::onTransferComplete(&g_spiBus, false);	// what the SPI interrupt does
		return true;
	}
	bool halReceive(uint8_t* rx, uint16_t n) override {
		for (uint16_t i = 0; i < n; ++i) rx[i] = chip.xfer(0x00);
		BusTransport::onTransferComplete(&g_spiBus, false);
		return true;
	}
	void halCsLow() override { chip.select(); }
	void halCsHigh() override { chip.deselect(); }
private:
	SimVl53l8cx& chip;
};

struct SimPins : VL53::iVl53l8cxPins {
	explicit SimPins(SimVl53l8cx& c) : chip(c) {}
	void lpn(bool high) override { chip.lpn(high); if (!high) ++cycles; }
	int cycles = 0;
	SimVl53l8cx& chip;
};

#endif
