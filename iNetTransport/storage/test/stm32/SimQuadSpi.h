/*
 * SimQuadSpi.h
 *
 *  An STM32 QUADSPI peripheral in indirect and automatic polling modes,
 *  simulated at register level for QspiNorFlash_hal_test, under ST's real
 *  stm32l4xx_hal_qspi.c, with a SimQspiChip (test/sim/SimQspiNor.h) on its
 *  lines.
 *
 *  The HAL reaches the registers through the stand-in stm32l4xx.h's
 *  QUADSPI, a page of memory that is kept inaccessible: each access faults,
 *  the handler (SimQuadSpi.cpp) opens the page, puts the register's value
 *  there for a read (a byte from the FIFO for DR), single-steps the
 *  instruction (the trap flag) and closes the page again, handing a write's
 *  value to the simulation. So every access the HAL makes is seen, the byte
 *  accesses to DR through a uint8_t pointer included. x86-64 Linux only,
 *  and not under a sanitizer (their own SIGSEGV handling).
 *
 *  The register behaviour is general knowledge of ST's reference manuals
 *  (RM0351 for the L4), not checked against one here:
 *  - a command starts when the last thing it needs is written: CCR with no
 *    address in read, polling or no-data modes; AR with an address in those
 *    modes; the first byte in DR in indirect write mode with data. (An
 *    inference: it is what makes ST's own sequence, a command configured in
 *    write mode and then switched to read, work.)
 *  - while BUSY, writes to CCR, AR, ABR and DLR are ignored (counted);
 *  - the 16 byte FIFO: FTF in read mode when FLEVEL >= FTHRES + 1, or the
 *    transfer is done with bytes left; in write mode when the free bytes
 *    >= FTHRES + 1 and bytes are still wanted. The bus clock stops while the
 *    FIFO is full (read) or empty (write);
 *  - TCF at the end of a command; BUSY until it ends and the FIFO is empty;
 *  - polling: the status byte read every PIR cycles after the previous
 *    read, SMF on a match (AND of the unmasked bits), stopping with APMS;
 *  - ABORT stops whatever is going on, flushes the FIFO and sets TCF;
 *  - FCR's bits clear TEF, TCF, SMF, TOF;
 *  - an address beyond 2^(FSIZE+1) is a transfer error (TEF);
 *  - with `readErratum` (on: the part is an L475) a finished read keeps
 *    BUSY set and puts extra bytes in the FIFO until aborted, the
 *    behaviour ST's HAL works around ("Extra data written in the FIFO at
 *    the end of a read transfer"); how many bytes and when is made up.
 *  Faults: hang (commands never end), failNext (the next command ends with
 *  a transfer error).
 */
#pragma once
#include <cstdint>
#include <deque>
#include <vector>
#include "stm32l4xx.h"
#include "SimQspiNor.h"

namespace sim {

class QuadSpi {
public:
	QuadSpi(SimQspiChip& chip, const uint64_t& nowUs, uint32_t hclkHz = 80000000);
	~QuadSpi();

	// Moves the peripheral on to the present.
	void step();
	bool irqPending() const;
	uint32_t clockHz() const { return hclk_ / (((r_[CR] >> 24) & 0xFF) + 1); }

	bool readErratum = true;
	bool hang = false;
	bool failNext = false;

	// ---- what happened ----
	int ignoredWrites = 0;      // to CCR, AR, ABR, DLR while BUSY
	int ignoredOther = 0;       // of those, all but AR during a command without an address (ST's HAL writes it then)
	int commands = 0, polls = 0, aborts = 0, transferErrors = 0;
	int drOverruns = 0, drUnderruns = 0, startsWhileDisabled = 0;
	int erratumBytes = 0;

	// From the access trap (SimQuadSpi.cpp).
	uint32_t read(uint32_t off);
	void write(uint32_t off, uint32_t value);

private:
	enum { CR, DCR, SR, FCR, DLR, CCR, AR, ABR, DR, PSMKR, PSMAR, PIR, LPTR, NREGS };
	enum class Op { None, NoData, Read, Write, Poll };

	uint32_t fmode() const { return (r_[CCR] >> 26) & 3; }
	uint32_t dmode() const { return (r_[CCR] >> 24) & 3; }
	uint32_t admode() const { return (r_[CCR] >> 10) & 3; }
	uint32_t threshold() const { return ((r_[CR] >> 8) & 0xF) + 1; }
	bool busy() const;
	uint32_t status() const;
	void maybeStart(int trigger);
	void start();
	QspiCommand command() const;
	uint64_t cyclesNs(uint64_t cycles) const;
	uint64_t headerCycles() const;
	uint64_t byteCycles() const;
	void finish();
	void abortNow();

	SimQspiChip& chip_;
	const uint64_t& now_;
	uint32_t hclk_;
	uint32_t r_[NREGS] = {};
	uint32_t flags_ = 0;          // TEF, TCF, SMF, TOF (SR bits 0, 1, 3, 4)
	std::deque<uint8_t> fifo_;
	Op op_ = Op::None;
	bool started_ = false;        // the command is on the lines
	bool lingering_ = false;      // the read erratum: BUSY after the end
	uint32_t total_ = 0, moved_ = 0;
	std::vector<uint8_t> data_;   // a read's bytes, from the chip at the start
	uint64_t nextAt_ = 0;         // ns
	bool failThis_ = false;
};

}  // namespace sim
