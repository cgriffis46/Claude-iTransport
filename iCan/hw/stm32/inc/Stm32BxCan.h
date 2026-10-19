/*
 * Stm32BxCan.h
 *
 *  An STM32's own CAN controller (bxCAN: the F1, F2, F4, F7, L4 and
 *  others), through ST's HAL CAN driver (HAL_CAN_*), as an iCan:
 *
 *      Stm32BxCan can(&hcan1);                        // the CubeMX handle
 *      can.start(can::defaultConfig(500000));
 *      for(;;){ can.main(HAL_GetTick()); }            // its own thread (xStm32BxCan)
 *
 *  CubeMX: CAN1 activated, its pins (CAN1_RX, CAN1_TX) to the transceiver,
 *  the RX0, TX and SCE interrupts enabled in NVIC (CubeMX then writes the
 *  handlers that call HAL_CAN_IRQHandler()). The bit timing CubeMX shows
 *  doesn't matter: start() computes its own from PCLK1. Compile
 *  Stm32CanItCallbacks.cpp into the application (it overrides the HAL's
 *  weak callbacks, so never from a static library), and keep
 *  USE_HAL_CAN_REGISTER_CALLBACKS at 0.
 *
 *  start() de-initialises and initialises the peripheral (HAL_CAN_DeInit,
 *  HAL_CAN_Init with the computed timing and the mode), lets every frame
 *  into FIFO 0 (filter bank 0, 32 bit mask 0), turns on the interrupts
 *  (FIFO 0 message pending and overrun, TX mailbox empty, error warning,
 *  passive and bus-off) and starts it. These HAL calls wait for the
 *  peripheral's acknowledgements (up to CAN_TIMEOUT_VALUE, 10 ms each);
 *  they run in main(), so its thread may be held that long.
 *
 *  Received frames are taken from FIFO 0 in the RX interrupt, straight
 *  into the receive queue (three hardware mailboxes, then kRxQueue). Frames
 *  to send are put into the TX mailboxes by main(): with cfg.inOrder the
 *  mailboxes go out in the order they were filled (TXFP), otherwise by
 *  identifier, lowest first. Both use all three mailboxes.
 *
 *  Never optimistic: main() reads ESR every kPollMs (and after an error
 *  interrupt) for TEC, REC and the error state, and checks the HAL's
 *  state; a HAL call that fails is a fault, tried again after
 *  kErrorBackoffMs. Bus-off: the peripheral's automatic recovery (ABOM) is
 *  off, the pending mailboxes are aborted and it is put into
 *  initialisation mode, off the bus, until start(), or after
 *  cfg.busOffRestartMs with cfg.autoRestart. Frames queued are dropped.
 *  Stats::busErrors isn't counted: the last error code interrupt would
 *  fire on every error frame.
 *
 *  Not run on a chip. The HAL's behaviour is from ST's
 *  stm32l4xx_hal_driver v1.13.6, which the host test runs.
 */

#ifndef STM32_BXCAN_H_
#define STM32_BXCAN_H_

#include <stdint.h>
#include <string.h>
#include <atomic>
#include "main.h"   // the application's CubeMX main.h: the HAL, with HAL_CAN_MODULE_ENABLED
#include "iCan.h"
#include "iClock.h"
#include "BxCanTiming.h"

class Stm32BxCan : public can::iCan {
public:
	static constexpr uint32_t kPollMs = 10;          // ESR read at least this often
	static constexpr uint32_t kErrorBackoffMs = 1000;
	static constexpr uint32_t kIdleSleepMs = 100;
	static constexpr uint8_t  kRxQueue = 32;
	static constexpr uint8_t  kTxQueue = 8;
	static constexpr uint8_t  kMaxInstances = 3;     // CAN1..CAN3

	// pclkHz: the CAN kernel clock; 0 reads HAL_RCC_GetPCLK1Freq() at start().
	explicit Stm32BxCan(CAN_HandleTypeDef* hcan, uint32_t pclkHz = 0);
	virtual ~Stm32BxCan();

	void main(uint32_t nowMs);

	bool start(const can::Config& cfg) override;
	void stop() override;
	bool send(const can::Frame& f) override;
	bool receive(can::Frame* f) override;
	can::State state() const override { return _canState.load(std::memory_order_relaxed); }
	uint8_t txErrorCount() const override { return _tec; }
	uint8_t rxErrorCount() const override { return _rec; }
	const can::Stats& stats() const override { return _st; }
	uint8_t txPending() const override;

	void setClock(iClock* clock) { _clock = clock; }
	const bxcan::Timing& timing() const { return _timing; }

	// From the HAL callbacks (Stm32CanItCallbacks.cpp), in the interrupt.
	static void onRxPending(CAN_HandleTypeDef* hcan, uint32_t fifo);
	static void onTxComplete(CAN_HandleTypeDef* hcan);
	static void onError(CAN_HandleTypeDef* hcan);

protected:
	// sleep() when there is nothing to do; wake() from the interrupts and
	// from start(), stop() and send(). An OS version blocks and wakes the
	// thread (xStm32BxCan).
	virtual void sleep(uint32_t ms) { (void)ms; }
	virtual void wake() {}
	bool workPending() const {
		return _irqWork.load(std::memory_order_acquire) || _req.load(std::memory_order_acquire) != Req::None;
	}

private:
	enum class Req : uint8_t { None, Start, Stop };
	enum class Phase : uint8_t { Stopped, Running, BusOff, Fault };

	static Stm32BxCan* find(CAN_HandleTypeDef* hcan);
	bool handleRequest(uint32_t nowMs);
	bool configure(uint32_t nowMs);
	void halt();                       // mailboxes aborted, initialisation mode
	void fault(uint32_t nowMs, const char* what);
	void readEsr(uint32_t nowMs);
	void loadMailboxes();
	void dropTx() { _txTail.store(_txHead.load(std::memory_order_acquire), std::memory_order_release); }
	void setState(can::State s) { _canState.store(s, std::memory_order_relaxed); }
	uint32_t nowTicks() const { return _clock ? _clock->now() : HAL_GetTick(); }

	CAN_HandleTypeDef* _hcan;
	uint32_t _pclkHz;
	can::Config _cfg;
	can::Config _reqCfg;
	bxcan::Timing _timing = {1, 1, 2, 1};
	std::atomic<Req> _req{Req::None};
	std::atomic<can::State> _canState{can::State::Stopped};
	Phase    _phase = Phase::Stopped;
	bool     _wanted = false;
	uint32_t _phaseMs = 0;
	uint32_t _lastPollMs = 0;
	uint8_t  _tec = 0, _rec = 0;
	std::atomic<bool> _irqWork{false};   // an interrupt asked main() to look

	can::Frame _rxq[kRxQueue];
	std::atomic<uint8_t> _rxHead{0}, _rxTail{0};   // the RX interrupt writes head, receive() tail
	can::Frame _txq[kTxQueue];
	std::atomic<uint8_t> _txHead{0}, _txTail{0};   // send() writes head, main() tail

	iClock* _clock = nullptr;
	can::Stats _st = {};

	static Stm32BxCan* s_instances[kMaxInstances];
};

#endif /* STM32_BXCAN_H_ */
