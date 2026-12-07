/*
 * Stm32QspiBus.cpp
 *
 *  See Stm32QspiBus.h.
 */
#include "Stm32QspiBus.h"

namespace {
Stm32QspiBus* s_buses[2] = {nullptr, nullptr};
QSPI_HandleTypeDef* s_handles[2] = {nullptr, nullptr};

uint32_t lines(uint8_t n, uint32_t one, uint32_t two, uint32_t four) {
	return n == 1 ? one : n == 2 ? two : n == 4 ? four : 0;
}
}  // namespace

Stm32QspiBus::Stm32QspiBus(QSPI_HandleTypeDef* h, Prescalers p, uint32_t halTimeoutMs)
	: h_(h), p_(p), halTimeoutMs_(halTimeoutMs) {
	for (int i = 0; i < 2; ++i) {
		if (s_buses[i] == nullptr) {
			s_handles[i] = h;
			s_buses[i] = this;
			break;
		}
	}
}

Stm32QspiBus::~Stm32QspiBus() {
	for (int i = 0; i < 2; ++i) {
		if (s_buses[i] == this) {
			s_buses[i] = nullptr;
			s_handles[i] = nullptr;
		}
	}
}

void Stm32QspiBus::onDone(QSPI_HandleTypeDef* h, bool failed) {
	for (int i = 0; i < 2; ++i) {
		if (s_handles[i] == h && s_buses[i] != nullptr) {
			Stm32QspiBus* b = s_buses[i];
			if (!b->busy_) return;   // nothing of ours under way (an abort's completion)
			if (failed) ++b->stats_.failures;
			b->failed_ = failed;
			b->busy_ = false;
			return;
		}
	}
}

void Stm32QspiBus::toHal(const QspiCommand& c, QSPI_CommandTypeDef& h, uint32_t nbData) {
	h.Instruction = c.instruction;
	h.InstructionMode = lines(c.instructionLines, QSPI_INSTRUCTION_1_LINE, QSPI_INSTRUCTION_2_LINES,
	                          QSPI_INSTRUCTION_4_LINES);
	h.Address = c.address;
	h.AddressMode = lines(c.addressLines, QSPI_ADDRESS_1_LINE, QSPI_ADDRESS_2_LINES, QSPI_ADDRESS_4_LINES);
	static const uint32_t addrSize[4] = {QSPI_ADDRESS_8_BITS, QSPI_ADDRESS_16_BITS, QSPI_ADDRESS_24_BITS,
	                                     QSPI_ADDRESS_32_BITS};
	h.AddressSize = addrSize[(c.addressBytes - 1) & 3];
	h.AlternateBytes = c.alt;
	h.AlternateByteMode = lines(c.altLines, QSPI_ALTERNATE_BYTES_1_LINE, QSPI_ALTERNATE_BYTES_2_LINES,
	                            QSPI_ALTERNATE_BYTES_4_LINES);
	static const uint32_t altSize[4] = {QSPI_ALTERNATE_BYTES_8_BITS, QSPI_ALTERNATE_BYTES_16_BITS,
	                                    QSPI_ALTERNATE_BYTES_24_BITS, QSPI_ALTERNATE_BYTES_32_BITS};
	h.AlternateBytesSize = altSize[(c.altBytes - 1) & 3];
	h.DummyCycles = c.dummyCycles;
	h.DataMode = lines(c.dataLines, QSPI_DATA_1_LINE, QSPI_DATA_2_LINES, QSPI_DATA_4_LINES);
	h.NbData = nbData;
	h.DdrMode = QSPI_DDR_MODE_DISABLE;
	h.DdrHoldHalfCycle = QSPI_DDR_HHC_ANALOG_DELAY;
	h.SIOOMode = QSPI_SIOO_INST_EVERY_CMD;
}

// The handle's state for a new operation: our timeout (HAL_QSPI_Init
// leaves its 5 s default), busy until the interrupt says otherwise.
bool Stm32QspiBus::start() {
	if (busy_) return false;
	HAL_QSPI_SetTimeout(h_, halTimeoutMs_);
	failed_ = false;
	busy_ = true;
	++stats_.operations;
	return true;
}

// A HAL call that didn't start the operation: HAL_BUSY is the handle still
// in use (the L475's workaround abort, finishing); HAL_ERROR or HAL_TIMEOUT
// can leave it in its error state, which nothing but an initialisation
// leaves.
bool Stm32QspiBus::halFailed(HAL_StatusTypeDef st) {
	busy_ = false;
	--stats_.operations;
	if (st != HAL_BUSY) {
		++stats_.halErrors;
		recover();
	}
	return false;
}

void Stm32QspiBus::recover() {
	(void)HAL_QSPI_Abort(h_);
	if (h_->State != HAL_QSPI_STATE_READY) {
		++stats_.reinits;
		(void)HAL_QSPI_Init(h_);
		HAL_QSPI_SetTimeout(h_, halTimeoutMs_);
	}
}

bool Stm32QspiBus::beginCommand(const QspiCommand& c) {
	if (c.dataLines != 0 || !start()) return false;
	QSPI_CommandTypeDef cmd;
	toHal(c, cmd, 0);
	const HAL_StatusTypeDef st = HAL_QSPI_Command_IT(h_, &cmd);
	return st == HAL_OK ? true : halFailed(st);
}

bool Stm32QspiBus::data(const QspiCommand& c, uint8_t* buf, size_t len, bool write) {
	if (c.dataLines == 0 || len == 0 || buf == nullptr || len > 0xFFFFFFFFu || !start()) return false;
	QSPI_CommandTypeDef cmd;
	toHal(c, cmd, static_cast<uint32_t>(len));
	HAL_StatusTypeDef st = HAL_QSPI_Command(h_, &cmd, halTimeoutMs_);
	if (st != HAL_OK) return halFailed(st);
	st = write ? HAL_QSPI_Transmit_IT(h_, buf) : HAL_QSPI_Receive_IT(h_, buf);
	return st == HAL_OK ? true : halFailed(st);
}

bool Stm32QspiBus::beginRead(const QspiCommand& c, uint8_t* buf, size_t len) {
	return data(c, buf, len, false);
}

bool Stm32QspiBus::beginWrite(const QspiCommand& c, const uint8_t* d, size_t len) {
	return data(c, const_cast<uint8_t*>(d), len, true);   // the HAL only reads it
}

bool Stm32QspiBus::beginPoll(const QspiCommand& c, uint8_t mask, uint8_t match, uint16_t interval) {
	if (c.dataLines == 0 || !start()) return false;
	QSPI_CommandTypeDef cmd;
	toHal(c, cmd, 1);
	QSPI_AutoPollingTypeDef cfg;
	cfg.Match = match;
	cfg.Mask = mask;
	cfg.MatchMode = QSPI_MATCH_MODE_AND;
	cfg.StatusBytesSize = 1;
	cfg.Interval = interval;
	cfg.AutomaticStop = QSPI_AUTOMATIC_STOP_ENABLE;
	const HAL_StatusTypeDef st = HAL_QSPI_AutoPolling_IT(h_, &cmd, &cfg);
	return st == HAL_OK ? true : halFailed(st);
}

void Stm32QspiBus::abort() {
	++stats_.aborts;
	const bool wasBusy = busy_;
	recover();
	if (wasBusy) failed_ = true;
	busy_ = false;
}

void Stm32QspiBus::setFastClock(bool fast) {
	const uint32_t want = fast ? p_.fast : p_.slow;
	if (h_->Init.ClockPrescaler == want) return;
	h_->Init.ClockPrescaler = want;
	(void)HAL_QSPI_Init(h_);
	HAL_QSPI_SetTimeout(h_, halTimeoutMs_);
}
