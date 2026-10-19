#include "Stm32BxCan.h"
#include "DebugLog.h"

Stm32BxCan* Stm32BxCan::s_instances[Stm32BxCan::kMaxInstances] = {nullptr, nullptr, nullptr};

Stm32BxCan::Stm32BxCan(CAN_HandleTypeDef* hcan, uint32_t pclkHz)
	: _hcan(hcan), _pclkHz(pclkHz), _cfg(can::defaultConfig(500000)), _reqCfg(_cfg) {
	memset(_rxq, 0, sizeof _rxq);
	memset(_txq, 0, sizeof _txq);
	for (uint8_t i = 0; i < kMaxInstances; ++i) {
		if (s_instances[i] == nullptr) { s_instances[i] = this; break; }
	}
}

Stm32BxCan::~Stm32BxCan() {
	for (uint8_t i = 0; i < kMaxInstances; ++i) if (s_instances[i] == this) s_instances[i] = nullptr;
}

Stm32BxCan* Stm32BxCan::find(CAN_HandleTypeDef* hcan) {
	for (uint8_t i = 0; i < kMaxInstances; ++i) {
		if (s_instances[i] != nullptr && s_instances[i]->_hcan == hcan) return s_instances[i];
	}
	return nullptr;
}

// ---- iCan ----

bool Stm32BxCan::start(const can::Config& cfg) {
	bxcan::Timing t;
	const uint32_t pclk = _pclkHz ? _pclkHz : HAL_RCC_GetPCLK1Freq();
	if (cfg.mode != can::Mode::Normal && cfg.mode != can::Mode::ListenOnly && cfg.mode != can::Mode::Loopback) return false;
	if (!bxcan::computeTiming(pclk, cfg.bitrate, cfg.samplePointPermille, &t)) return false;
	_reqCfg = cfg;
	_req.store(Req::Start, std::memory_order_release);
	wake();
	return true;
}

void Stm32BxCan::stop() {
	_req.store(Req::Stop, std::memory_order_release);
	wake();
}

bool Stm32BxCan::send(const can::Frame& f) {
	if (!can::valid(f)) return false;
	const can::State s = state();
	if (s != can::State::ErrorActive && s != can::State::ErrorWarning && s != can::State::ErrorPassive) return false;
	if (_cfg.mode == can::Mode::ListenOnly) return false;
	const uint8_t head = _txHead.load(std::memory_order_relaxed);
	const uint8_t tail = _txTail.load(std::memory_order_acquire);
	if ((uint8_t)(head - tail) >= kTxQueue) return false;
	_txq[head % kTxQueue] = f;
	_txHead.store((uint8_t)(head + 1), std::memory_order_release);
	wake();
	return true;
}

bool Stm32BxCan::receive(can::Frame* f) {
	const uint8_t tail = _rxTail.load(std::memory_order_relaxed);
	const uint8_t head = _rxHead.load(std::memory_order_acquire);
	if (head == tail) return false;
	*f = _rxq[tail % kRxQueue];
	_rxTail.store((uint8_t)(tail + 1), std::memory_order_release);
	return true;
}

uint8_t Stm32BxCan::txPending() const {
	uint8_t n = (uint8_t)(_txHead.load(std::memory_order_acquire) - _txTail.load(std::memory_order_acquire));
	if (_phase == Phase::Running) n = (uint8_t)(n + 3 - HAL_CAN_GetTxMailboxesFreeLevel(_hcan));
	return n;
}

// ---- interrupts ----

// Every frame in the FIFO, into the receive queue.
void Stm32BxCan::onRxPending(CAN_HandleTypeDef* hcan, uint32_t fifo) {
	Stm32BxCan* self = find(hcan);
	CAN_RxHeaderTypeDef h;
	uint8_t data[8];
	while (HAL_CAN_GetRxFifoFillLevel(hcan, fifo) > 0) {
		if (HAL_CAN_GetRxMessage(hcan, fifo, &h, data) != HAL_OK) break;
		if (self == nullptr) continue;
		can::Frame f;
		memset(&f, 0, sizeof f);
		f.extended = h.IDE == CAN_ID_EXT;
		f.id = f.extended ? h.ExtId : h.StdId;
		f.rtr = h.RTR == CAN_RTR_REMOTE;
		f.dlc = (uint8_t)(h.DLC > 8 ? 8 : h.DLC);
		if (!f.rtr) memcpy(f.data, data, f.dlc);
		f.ticks = self->nowTicks();
		const uint8_t head = self->_rxHead.load(std::memory_order_relaxed);
		if ((uint8_t)(head - self->_rxTail.load(std::memory_order_acquire)) >= kRxQueue) {
			++self->_st.rxDropped;
			continue;
		}
		self->_rxq[head % kRxQueue] = f;
		self->_rxHead.store((uint8_t)(head + 1), std::memory_order_release);
		++self->_st.rxFrames;
	}
}

void Stm32BxCan::onTxComplete(CAN_HandleTypeDef* hcan) {
	Stm32BxCan* self = find(hcan);
	if (self == nullptr) return;
	++self->_st.txFrames;
	self->_irqWork.store(true, std::memory_order_release);
	self->wake();
}

void Stm32BxCan::onError(CAN_HandleTypeDef* hcan) {
	Stm32BxCan* self = find(hcan);
	const uint32_t code = HAL_CAN_GetError(hcan);
	(void)HAL_CAN_ResetError(hcan);
	if (self == nullptr) return;
	if (code & HAL_CAN_ERROR_RX_FOV0) ++self->_st.rxOverflows;
	self->_irqWork.store(true, std::memory_order_release);   // the error state may have changed: read ESR
	self->wake();
}

// ---- main ----

void Stm32BxCan::fault(uint32_t nowMs, const char* what) {
	DBG_FAULT("bxcan", what, (int32_t)_hcan->ErrorCode, (int32_t)_hcan->State);
	(void)what;
	++_st.faults;
	dropTx();
	setState(can::State::Fault);
	_phase = Phase::Fault;
	_phaseMs = nowMs;
}

// Off the bus: pending mailboxes aborted, initialisation mode.
void Stm32BxCan::halt() {
	if (HAL_CAN_GetState(_hcan) == HAL_CAN_STATE_LISTENING) {
		(void)HAL_CAN_AbortTxRequest(_hcan, CAN_TX_MAILBOX0 | CAN_TX_MAILBOX1 | CAN_TX_MAILBOX2);
		(void)HAL_CAN_Stop(_hcan);
	}
	dropTx();
}

bool Stm32BxCan::configure(uint32_t nowMs) {
	const uint32_t pclk = _pclkHz ? _pclkHz : HAL_RCC_GetPCLK1Freq();
	if (!bxcan::computeTiming(pclk, _cfg.bitrate, _cfg.samplePointPermille, &_timing)) {   // the clock changed since start()
		fault(nowMs, "timing");
		return false;
	}
	setState(can::State::Stopped);
	dropTx();
	if (HAL_CAN_GetState(_hcan) != HAL_CAN_STATE_RESET) (void)HAL_CAN_DeInit(_hcan);

	CAN_InitTypeDef& in = _hcan->Init;
	in.Prescaler = _timing.prescaler;
	in.Mode = _cfg.mode == can::Mode::Loopback ? CAN_MODE_SILENT_LOOPBACK
	        : _cfg.mode == can::Mode::ListenOnly ? CAN_MODE_SILENT : CAN_MODE_NORMAL;
	in.SyncJumpWidth = _timing.btrSjw();
	in.TimeSeg1 = _timing.btrBs1();
	in.TimeSeg2 = _timing.btrBs2();
	in.TimeTriggeredMode = DISABLE;
	in.AutoBusOff = DISABLE;            // bus-off: off until start() or the restart
	in.AutoWakeUp = DISABLE;
	in.AutoRetransmission = ENABLE;
	in.ReceiveFifoLocked = DISABLE;     // an overrun keeps the newest
	in.TransmitFifoPriority = _cfg.inOrder ? ENABLE : DISABLE;
	if (HAL_CAN_Init(_hcan) != HAL_OK) { fault(nowMs, "init"); return false; }

	CAN_FilterTypeDef f;
	memset(&f, 0, sizeof f);
	f.FilterBank = 0;
	f.FilterMode = CAN_FILTERMODE_IDMASK;
	f.FilterScale = CAN_FILTERSCALE_32BIT;
	f.FilterIdHigh = 0;
	f.FilterIdLow = 0;
	f.FilterMaskIdHigh = 0;              // every bit "don't care": every frame
	f.FilterMaskIdLow = 0;
	f.FilterFIFOAssignment = CAN_FILTER_FIFO0;
	f.FilterActivation = CAN_FILTER_ENABLE;
	f.SlaveStartFilterBank = 14;         // only used where there is a CAN2
	if (HAL_CAN_ConfigFilter(_hcan, &f) != HAL_OK) { fault(nowMs, "filter"); return false; }

	const uint32_t its = CAN_IT_RX_FIFO0_MSG_PENDING | CAN_IT_RX_FIFO0_OVERRUN | CAN_IT_TX_MAILBOX_EMPTY |
	                     CAN_IT_ERROR_WARNING | CAN_IT_ERROR_PASSIVE | CAN_IT_BUSOFF | CAN_IT_ERROR;
	if (HAL_CAN_ActivateNotification(_hcan, its) != HAL_OK) { fault(nowMs, "notify"); return false; }
	if (HAL_CAN_Start(_hcan) != HAL_OK) { fault(nowMs, "start"); return false; }

	_phase = Phase::Running;
	_lastPollMs = nowMs;
	_tec = _rec = 0;
	setState(can::State::ErrorActive);
	DBG_EVENT("bxcan", "on", (int32_t)(_cfg.bitrate / 1000), (int32_t)_cfg.mode, (int32_t)_timing.samplePoint());
	readEsr(nowMs);
	return true;
}

bool Stm32BxCan::handleRequest(uint32_t nowMs) {
	const Req r = _req.exchange(Req::None, std::memory_order_acq_rel);
	if (r == Req::Start) {
		_cfg = _reqCfg;
		_wanted = true;
		configure(nowMs);
		return true;
	}
	if (r == Req::Stop) {
		_wanted = false;
		halt();
		setState(can::State::Stopped);
		_phase = Phase::Stopped;
		return true;
	}
	return false;
}

// TEC, REC and the error state from ESR; bus-off takes it off the bus.
void Stm32BxCan::readEsr(uint32_t nowMs) {
	const uint32_t esr = _hcan->Instance->ESR;
	_tec = (uint8_t)((esr & CAN_ESR_TEC) >> CAN_ESR_TEC_Pos);
	_rec = (uint8_t)((esr & CAN_ESR_REC) >> CAN_ESR_REC_Pos);
	if (HAL_CAN_GetState(_hcan) != HAL_CAN_STATE_LISTENING) { fault(nowMs, "state"); return; }
	can::State s = can::State::ErrorActive;
	if (esr & CAN_ESR_BOFF) s = can::State::BusOff;
	else if (esr & CAN_ESR_EPVF) s = can::State::ErrorPassive;
	else if (esr & CAN_ESR_EWGF) s = can::State::ErrorWarning;
	if (s != state()) DBG_EVENT("bxcan", "state", (int32_t)s, (int32_t)_tec, (int32_t)_rec);
	if (s == can::State::BusOff) {
		++_st.busOffs;
		DBG_FAULT("bxcan", "bus-off", (int32_t)_tec);
		halt();
		setState(can::State::BusOff);
		_phase = Phase::BusOff;
		_phaseMs = nowMs;
		return;
	}
	setState(s);
}

// Queued frames into free mailboxes.
void Stm32BxCan::loadMailboxes() {
	while (HAL_CAN_GetTxMailboxesFreeLevel(_hcan) > 0) {
		const uint8_t tail = _txTail.load(std::memory_order_relaxed);
		if (_txHead.load(std::memory_order_acquire) == tail) return;
		const can::Frame& f = _txq[tail % kTxQueue];
		CAN_TxHeaderTypeDef h;
		memset(&h, 0, sizeof h);
		h.IDE = f.extended ? CAN_ID_EXT : CAN_ID_STD;
		if (f.extended) h.ExtId = f.id; else h.StdId = f.id;
		h.RTR = f.rtr ? CAN_RTR_REMOTE : CAN_RTR_DATA;
		h.DLC = f.dlc;
		h.TransmitGlobalTime = DISABLE;
		uint8_t data[8] = {0};
		if (!f.rtr) memcpy(data, f.data, f.dlc);
		uint32_t mailbox = 0;
		if (HAL_CAN_AddTxMessage(_hcan, &h, data, &mailbox) != HAL_OK) return;   // checked again next time
		_txTail.store((uint8_t)(tail + 1), std::memory_order_release);
	}
}

void Stm32BxCan::main(uint32_t nowMs) {
	if (handleRequest(nowMs)) return;
	switch (_phase) {
	case Phase::Stopped:
		sleep(kIdleSleepMs);
		break;

	case Phase::Running: {
		const bool irq = _irqWork.exchange(false, std::memory_order_acq_rel);
		if (irq || nowMs - _lastPollMs >= kPollMs) {
			_lastPollMs = nowMs;
			readEsr(nowMs);
			if (_phase != Phase::Running) break;
		}
		loadMailboxes();
		if (!workPending()) {
			const uint32_t waited = nowMs - _lastPollMs;
			sleep(waited < kPollMs ? kPollMs - waited : 1);
		}
		break;
	}

	case Phase::BusOff:
		if (_cfg.autoRestart && nowMs - _phaseMs >= _cfg.busOffRestartMs) {
			++_st.restarts;
			configure(nowMs);
		} else {
			sleep(kIdleSleepMs);
		}
		break;

	case Phase::Fault:
		if (nowMs - _phaseMs >= kErrorBackoffMs) {
			if (_wanted) {
				++_st.restarts;
				configure(nowMs);
			} else {
				setState(can::State::Stopped);
				_phase = Phase::Stopped;
			}
		} else {
			sleep(kIdleSleepMs);
		}
		break;
	}
}
