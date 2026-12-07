#pragma once
/*
 * Stm32QspiBus.h
 *
 *  iQspiBus (storage/inc/iQspiBus.h) on an STM32's QUADSPI through ST's HAL
 *  (stm32l4xx_hal_qspi.c and its F4/F7/H7 siblings, which share the API),
 *  in indirect mode with interrupts: the B-L475E-IOT01A's MX25R6435F on
 *  PE10 CLK, PE11 NCS, PE12..PE15 IO0..IO3 (AF10; ST's BSP).
 *
 *  The application initialises the peripheral (CubeMX's MX_QUADSPI_Init or
 *  by hand: FIFO threshold, sample shifting, flash size, chip-select high
 *  time, clock mode, and the pins in HAL_QSPI_MspInit), enables its
 *  interrupt (QUADSPI_IRQn, whose handler calls HAL_QSPI_IRQHandler) and
 *  compiles Stm32QspiItCallbacks.cpp (the HAL's weak callbacks; not from a
 *  static library, and USE_HAL_QSPI_REGISTER_CALLBACKS 0).
 *
 *  Each operation is started here and ended in the interrupt:
 *   - a command without data: HAL_QSPI_Command_IT -> CmdCpltCallback;
 *   - a read: HAL_QSPI_Command (with a data phase it only configures; it
 *     waits for the peripheral's BUSY flag first, bounded by halTimeoutMs),
 *     then HAL_QSPI_Receive_IT -> RxCpltCallback;
 *   - a write: HAL_QSPI_Command, HAL_QSPI_Transmit_IT -> TxCpltCallback;
 *   - a poll: HAL_QSPI_AutoPolling_IT (AND match, one status byte,
 *     automatic stop) -> StatusMatchCallback;
 *   - a transfer error -> ErrorCallback: failed.
 *  On the L471/475/476/485/486 the HAL aborts (Abort_IT) at the end of
 *  every read and write to clear BUSY (ST's workaround for the FIFO's
 *  extra data); the next operation's HAL call waits for that.
 *
 *  abort() is HAL_QSPI_Abort (it waits for the peripheral, bounded by
 *  halTimeoutMs); a handle the HAL left in its error state is initialised
 *  again (HAL_QSPI_Init with the same settings).
 *
 *  setFastClock(): the prescaler (Prescalers::fast or ::slow) written by
 *  HAL_QSPI_Init, as ST's BSP does after switching the MX25R to high
 *  performance (2 -> 26.7 MHz before, 1 -> 40 MHz after, at 80 MHz).
 *
 *  One instance per QUADSPI handle (two at most). Not run on a board yet.
 */

#include <stddef.h>
#include <stdint.h>
#include "main.h"   // the HAL for this project's STM32 family
#include "iQspiBus.h"

class Stm32QspiBus : public iQspiBus {
public:
	struct Prescalers {
		uint8_t slow;   // QUADSPI clock = HCLK / (prescaler + 1)
		uint8_t fast;
	};

	Stm32QspiBus(QSPI_HandleTypeDef* h, Prescalers p, uint32_t halTimeoutMs = 5);
	~Stm32QspiBus();

	bool beginCommand(const QspiCommand& cmd) override;
	bool beginRead(const QspiCommand& cmd, uint8_t* buf, size_t len) override;
	bool beginWrite(const QspiCommand& cmd, const uint8_t* data, size_t len) override;
	bool beginPoll(const QspiCommand& cmd, uint8_t mask, uint8_t match, uint16_t intervalCycles) override;
	bool isBusy() const override { return busy_; }
	bool lastOpFailed() const override { return failed_; }
	void abort() override;
	void setFastClock(bool fast) override;

	// What happened, for a log.
	struct Stats {
		uint32_t operations, failures, aborts, halErrors, reinits;
	};
	Stats stats() const { return stats_; }

	// From Stm32QspiItCallbacks.cpp (the interrupt).
	static void onDone(QSPI_HandleTypeDef* h, bool failed);

private:
	bool start();
	bool data(const QspiCommand& cmd, uint8_t* buf, size_t len, bool write);
	bool halFailed(HAL_StatusTypeDef st);
	void recover();
	static void toHal(const QspiCommand& c, QSPI_CommandTypeDef& h, uint32_t nbData);

	QSPI_HandleTypeDef* h_;
	Prescalers          p_;
	uint32_t            halTimeoutMs_;
	volatile bool       busy_ = false;
	volatile bool       failed_ = false;
	Stats               stats_ = {0, 0, 0, 0, 0};
};
