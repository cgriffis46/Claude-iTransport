#include "Stm32EsWifiSpiBus.h"

namespace {

// Sent while reading. Not const: the HAL takes a uint8_t*.
uint16_t s_zero = 0;

// ST's SPI_WIFI_DelayUs(): cycles on the DWT counter, also bounded by the
// loop count (each pass is at least a cycle), so a counter that doesn't
// run can't hold it for ever.
void delayUs(uint32_t us) {
	const uint32_t n = (SystemCoreClock / 1000000u) * us;
	const uint32_t t0 = DWT->CYCCNT;
	for (uint32_t i = 0; i < n && (DWT->CYCCNT - t0) < n; ++i) {
	}
}

} // namespace

Stm32EsWifiSpiBus::Stm32EsWifiSpiBus(SPI_HandleTypeDef* hspi, const Stm32EsWifiPins& pins)
	: BusTransport(hspi, nullptr), _hspi(hspi), _pins(pins) {}

void Stm32EsWifiSpiBus::begin() {
	CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
	DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
	csHigh();
	if (_pins.wakePort) HAL_GPIO_WritePin(_pins.wakePort, _pins.wakePin, _pins.wakeHigh ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

void Stm32EsWifiSpiBus::csLow() { HAL_GPIO_WritePin(_pins.csPort, _pins.csPin, GPIO_PIN_RESET); }
void Stm32EsWifiSpiBus::csHigh() { HAL_GPIO_WritePin(_pins.csPort, _pins.csPin, GPIO_PIN_SET); }

bool Stm32EsWifiSpiBus::esReady() const {
	return HAL_GPIO_ReadPin(_pins.readyPort, _pins.readyPin) == GPIO_PIN_SET;
}

void Stm32EsWifiSpiBus::wake() {
	void (*fn)(void*) = _wake;
	if (fn) fn(_wakeCtx);
}

void Stm32EsWifiSpiBus::onReadyRiseFromIsr() {
	_rises = _rises + 1;
	wake();
}

void Stm32EsWifiSpiBus::esReset(bool asserted) {
	if (asserted && isBusy()) {
		// A transfer that never ended: the driver gave up on it.
		HAL_SPI_Abort(_hspi);
		++_aborts;
		BusTransport::SignalTransferComplete(true);
		(void)isBusy();   // lands it: chip-select up, the bus free
	}
	if (asserted) csHigh();
	HAL_GPIO_WritePin(_pins.rstPort, _pins.rstPin, asserted ? GPIO_PIN_RESET : GPIO_PIN_SET);
	if (!asserted && _pins.wakePort) {
		HAL_GPIO_WritePin(_pins.wakePort, _pins.wakePin, _pins.wakeHigh ? GPIO_PIN_SET : GPIO_PIN_RESET);
	}
}

bool Stm32EsWifiSpiBus::esBeginWrite(const uint8_t* data, uint16_t len) {
	if (len == 0 || (len & 1u) != 0) return false;
	if (!beginTransfer()) return false;
	_reading = false;
	csLow();
	delayUs(15);
	const bool ok = HAL_SPI_Transmit_IT(_hspi, const_cast<uint8_t*>(data), static_cast<uint16_t>(len / 2u)) == HAL_OK;
	if (!ok) csHigh();
	return endIssue(ok);
}

bool Stm32EsWifiSpiBus::startWord() {
	uint8_t* dst;
	if (_got < _max) {
		dst = _buf + _got;
	} else {
		_truncated = true;
		dst = reinterpret_cast<uint8_t*>(&_word);
	}
	return HAL_SPI_TransmitReceive_IT(_hspi, reinterpret_cast<uint8_t*>(&s_zero), dst, 1) == HAL_OK;
}

bool Stm32EsWifiSpiBus::esBeginRead(uint8_t* buf, uint16_t max) {
	if (!beginTransfer()) return false;
	_reading = true;
	_buf = buf;
	_max = static_cast<uint16_t>(max & ~1u);
	_got = 0;
	_drained = 0;
	_truncated = false;
	csLow();
	delayUs(15);
	if (!esReady()) {
		// Nothing to read: an empty read, over at once.
		const bool issued = endIssue(true);
		SignalTransferComplete(false);
		return issued;
	}
	const bool ok = startWord();
	if (!ok) csHigh();
	return endIssue(ok);
}

// Interrupt: a word (or the whole write) is done. A read goes on while
// READY stays high.
bool Stm32EsWifiSpiBus::ContinueTransfer(bool& failed) {
	if (!_reading || failed) return false;
	if (_got < _max) {
		_got = static_cast<uint16_t>(_got + 2u);
	} else {
		_drained = static_cast<uint16_t>(_drained + 1u);
	}
	if (!esReady()) return false;
	if (_drained >= kDrainWords) {   // READY never falls: give up
		failed = true;
		return false;
	}
	if (!startWord()) {
		failed = true;
		return false;
	}
	return true;
}

void Stm32EsWifiSpiBus::SignalTransferComplete(bool failed) {
	BusTransport::SignalTransferComplete(failed);
	wake();
}

void Stm32EsWifiSpiBus::onTransferLanded() {
	csHigh();
	_reading = false;
}
