#pragma once
/*
 * Stm32EsWifiSpiBus.h
 *
 *  iEsWifiBus (ism43362/inc/iEsWifiBus.h) on an STM32 HAL SPI: the bus the
 *  Inventek ISM43362 needs, as the B-L475E-IOT01A wires it (ST's
 *  es_wifi_io.c in STM32CubeL4):
 *
 *      SPI3  PC10 SCK, PC11 MISO, PC12 MOSI (AF6), 16-bit words, mode 0,
 *            MSB first, software chip-select (ST: prescaler 8, 10 MHz at
 *            80 MHz)
 *      CS    PE0  (NSS, low to talk)
 *      RST   PE8  (RSTN, low holds the module in reset)
 *      WAKE  PB13 (WAKEUP: ST drives it low; Zephyr's devicetree calls it
 *            active high and drives it high: wakeHigh picks)
 *      READY PE1  (CMD/DATA READY, EXTI1 on the rising edge)
 *
 *  The pins are set up by the application (CubeMX or by hand), as GPIO
 *  outputs and an EXTI input; this class only drives and reads them.
 *  The application's HAL_GPIO_EXTI_Callback calls onReadyRiseFromIsr()
 *  for READY's pin. The SPI completion comes through itransport's
 *  Stm32SpiItCallbacks.cpp (BusTransport::onTransferComplete), as for
 *  every other SPI transport here: this class is a BusTransport.
 *
 *  A write is one HAL_SPI_Transmit_IT of the whole command. A read is one
 *  HAL_SPI_TransmitReceive_IT a word (0x0000 sent, as Zephyr's driver
 *  sends nothing; ST's sends its buffer's old bytes): after each, from the
 *  interrupt, READY is read and the next word started while it is high
 *  (ST reads it the same way, word by word, from its thread). Past max,
 *  words are read and dropped (truncated); past kDrainWords more, the read
 *  ends failed ("stuffing forever").
 *
 *  ST waits 15 us after lowering chip-select before clocking: so does this
 *  (a bounded wait on the DWT cycle counter, the only one here).
 *
 *  Nothing waits: esBusy() only looks. A transfer that never ends (no
 *  interrupt) is the driver's timeout; it then resets the module, and
 *  esReset(true) aborts the transfer (HAL_SPI_Abort, bounded by the HAL).
 *
 *  Not shared: the SPIRIT1 and the SPBTLE-RF are on the same SPI3 at 8
 *  bits. This class takes no bus mutex and sets no data size per transfer;
 *  sharing needs both (not written). Their chip-selects must be held high
 *  (the application's board set-up).
 *
 *  Not run on a board yet.
 */

#include <stdint.h>
#include "main.h"   // the HAL for this project's STM32 family (Stm32HalSPITransport.h's rule)
#include "BusTransport.h"
#include "iEsWifiBus.h"

struct Stm32EsWifiPins {
	GPIO_TypeDef* csPort;    uint16_t csPin;
	GPIO_TypeDef* rstPort;   uint16_t rstPin;
	GPIO_TypeDef* wakePort;  uint16_t wakePin;    // nullptr: not driven
	GPIO_TypeDef* readyPort; uint16_t readyPin;
	bool wakeHigh;           // WAKEUP's level while running (ST: low)
};

class Stm32EsWifiSpiBus : public iEsWifiBus, private BusTransport {
public:
	// Words dropped past a full buffer before the read ends failed.
	static constexpr uint16_t kDrainWords = 2048;

	// hspi: configured for 16-bit words by the application; outlives this.
	Stm32EsWifiSpiBus(SPI_HandleTypeDef* hspi, const Stm32EsWifiPins& pins);

	// Chip-select high, WAKEUP to its level, the cycle counter on. Before
	// the driver's first poll.
	void begin();

	// From HAL_GPIO_EXTI_Callback, for READY's pin.
	void onReadyRiseFromIsr();

	// iEsWifiBus
	bool esReady() const override;
	uint32_t esReadyRises() const override { return _rises; }
	void esReset(bool asserted) override;
	bool esBeginWrite(const uint8_t* data, uint16_t len) override;
	bool esBeginRead(uint8_t* buf, uint16_t max) override;
	bool esBusy() const override { return isBusy(); }
	bool esFailed() const override { return lastOpFailed(); }
	uint16_t esReadLength() const override { return _got; }
	bool esReadTruncated() const override { return _truncated; }
	void esSetWake(void (*fn)(void* ctx), void* ctx) override { _wakeCtx = ctx; _wake = fn; }

	uint32_t aborts() const { return _aborts; }

private:
	// BusTransport
	void SignalTransferComplete(bool failed) override;
	bool WaitForTransfer(uint32_t) override { return takeCompletion(); }   // never waits
	bool ContinueTransfer(bool& failed) override;
	void onTransferLanded() override;

	void csLow();
	void csHigh();
	void wake();
	bool startWord();

	SPI_HandleTypeDef* _hspi;
	Stm32EsWifiPins _pins;
	volatile uint32_t _rises = 0;
	void (*volatile _wake)(void*) = nullptr;
	void* volatile _wakeCtx = nullptr;

	// The read in flight (the interrupt moves it on).
	bool _reading = false;
	uint8_t* _buf = nullptr;
	uint16_t _max = 0;
	volatile uint16_t _got = 0;
	volatile uint16_t _drained = 0;
	volatile bool _truncated = false;
	uint16_t _word = 0;          // where a dropped word goes
	uint32_t _aborts = 0;
};
