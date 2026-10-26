/*
 * davis_sx1276.h
 *
 *  Davis Vantage Pro2 / Vue ISS receiver on an RFM95W (Semtech SX1276)
 *  in FSK mode, non-blocking state machine. The same receiver as
 *  davis_rfm69 (same DavisSchedule, DavisProtocol, packets, settings and
 *  clock handling) on the other radio: a board with an RFM95W can listen
 *  to a Davis ISS and, with rfm95 in LoRa mode, be a LoRa node too (not
 *  both at once: one radio).
 *
 *      davis_sx1276<Stm32HalSPITransport> radio(param, &hspi3, RFM_CS_GPIO_Port, RFM_CS_Pin, spi3Mutex);
 *
 *  Everything after param goes to the transport's constructor; on an
 *  SPITransport the constructor sets SPITransport::AddressBit::WriteHigh
 *  (the SX1276 sets bit 7 to write). No HAL and no RTOS header here.
 *
 *  What differs from the RFM69, and why:
 *
 *    Startup     RegVersion must read 0x12. RegOpMode is written to
 *                sleep twice, then standby: LongRangeMode (LoRa) only
 *                changes in sleep, so a chip left in LoRa by rfm95 is
 *                first put to sleep, then into FSK; the reset value
 *                (0x09) has LowFrequencyModeOn set, which is wrong for
 *                the HF port, and is cleared. Then the Davis settings,
 *                an image calibration, and the mode and sync word read
 *                back.
 *    Image calibration
 *                the SX1276 calibrates its receive chain at 434 MHz at
 *                power on; for 902-928 or 868 MHz it is calibrated again
 *                in the band (in standby, at the band's middle channel),
 *                at startup and after setBand(). RegImageCal is polled
 *                until it is done (a fault after 100 ms).
 *    RSSI and frequency error
 *                RegRssiValue follows the channel live, so read after
 *                PayloadReady it gives the noise after the packet, not
 *                the packet. They are read at SyncAddress instead, while
 *                the packet is still on the air (4.2 ms of payload
 *                follow the sync word), as LoRaMac-node does on DIO2.
 *                The frequency error reported is the AFC correction
 *                (RegAfc), as LoRaMac-node reports it. Wire DIO2
 *                (mapped to SyncAddress) and call onDio2(), or leave both
 *                interrupts off and poll every poll_ms: with DIO0 alone,
 *                the sync word is missed between 100 ms backstop polls
 *                and the RSSI is read late (stats().rssi_late counts it).
 *    No sync word tolerance
 *                the RFM69 setup allows 2 bit errors in the sync word;
 *                the SX1276 has no such setting. A packet whose sync word
 *                is hit is not heard; the schedule counts it as missed.
 *    No RSSI gate
 *                reception starts on a detected preamble (AGC and AFC
 *                then), not on an RSSI threshold; rssi_threshold_dbm is
 *                written to RegRssiThresh, which only sets the Rssi flag.
 *    RX restart  after a packet that keeps the radio on its channel, the
 *                receiver is restarted (RegRxConfig RestartRxWithoutPllLock,
 *                as LoRaMac-node does in continuous RX), on top of
 *                AutoRestartRxMode.
 *
 *  Register values: Semtech's LoRaMac-node (sx1276Regs-Fsk.h, sx1276.c),
 *  and the Davis numbers of davis_rfm69 (the bit rate, deviation and
 *  frequency registers use the same 32 MHz / 2^19 step on both chips).
 *  See SX1276FskRegs.h for what is general knowledge. Not run against
 *  an RFM95 or an ISS; checked against test/sim/SimDavisSx1276.h.
 */

#ifndef DAVIS_SX1276_H_
#define DAVIS_SX1276_H_

#include <stdint.h>
#include <type_traits>
#include <utility>
#include "ISensorTransport.h"
#include "SPITransport.h"
#include "SensorStateMachine.h"
#include "iClock.h"
#include "SX1276FskRegs.h"
#include "DavisProtocol.h"
#include "DavisSchedule.h"
#include "davis_rfm69.h"			// davis_param_t, davis_stats_t, davis_default_param()

namespace DAVIS {

typedef enum davis_sx1276_state_t{
	dsx_init = 0,
	dsx_read_version,
	dsx_wait_version,
	dsx_write_ops,					// the queued register writes, one transfer each
	dsx_wait_write_ops,
	dsx_cal_poll,					// RegImageCal until ImageCalRunning clears
	dsx_wait_cal_poll,
	dsx_verify_mode,				// RegOpMode: FSK standby
	dsx_wait_verify_mode,
	dsx_verify_sync,				// the sync word read back
	dsx_wait_verify_sync,
	dsx_plan,						// ask the schedule; retune if it says another channel
	dsx_listen,						// wait for SyncAddress, PayloadReady or the end of the plan; reads RegIrqFlags1 and 2
	dsx_wait_flags,
	dsx_read_signal,				// RSSI and AFC, at SyncAddress
	dsx_wait_signal,
	dsx_read_fifo,
	dsx_wait_fifo,
	dsx_error
}davis_sx1276_state_t;

struct davis_sx1276_param_t : public davis_param_t {
	// DIO2, mapped to SyncAddress, calls onDio2(). With dio0_interrupt
	// also set, the flags are then read only on the edges (and every
	// 100 ms as a backstop).
	bool dio2_interrupt;
};

inline davis_sx1276_param_t davis_sx1276_default_param() {
	davis_sx1276_param_t p;
	static_cast<davis_param_t&>(p) = davis_default_param();
	p.dio2_interrupt = false;
	return p;
}

struct davis_sx1276_stats_t : public davis_stats_t {
	uint32_t rssi_late;				// packets whose RSSI and AFC were read after PayloadReady (no SyncAddress seen)
	uint32_t image_cals;			// image calibrations done
};

template <typename TTransport>
class davis_sx1276 : public SensorStateMachine<TTransport, davis_sx1276_state_t> {
	static_assert(std::is_base_of<ISensorTransport, TTransport>::value,
		"davis_sx1276 needs an ISensorTransport (SPITransport, ...)");

	using Base = SensorStateMachine<TTransport, davis_sx1276_state_t>;

public:
	static constexpr uint32_t kBusTimeoutMs = 100;
	static constexpr uint32_t kErrorBackoffMs = 1000;
	static constexpr uint32_t kImageCalTimeoutMs = 100;
	static constexpr uint8_t kRing = 4;				// packets kept for readPacket()
	static constexpr uint8_t kMaxOps = 24;

	template <typename... TArgs>
	explicit davis_sx1276(const davis_sx1276_param_t& param, TArgs&&... transportArgs);

	void main(uint32_t nowMs);

	// As davis_rfm69::setClock().
	void setClock(iClock* clock);
	uint32_t ticksPerSecond() const { return clock_ ? clock_->ticksPerSecond() : 16000u; }

	// From DIO0's rising edge (PayloadReady): stamps the time. Safe in an
	// interrupt (iClock::now() is).
	void onDio0(uint32_t nowMs) {
		pr_ticks = clock_ ? clock_->now() : nowMs * 16u;
		pr_pending = true;
		irq_pending = true;
	}
	// The same with the time latched in hardware, in the clock's ticks
	// (Stm32RtcClock::timestamp(), DIO0 on the RTC_TS pin).
	void onDio0At(uint32_t ticks) { pr_ticks = ticks; pr_pending = true; irq_pending = true; }
	// From DIO2's rising edge (SyncAddress): the packet is arriving, read
	// its RSSI now. nowMs is not used; it matches onDio0().
	void onDio2(uint32_t nowMs) { (void)nowMs; irq_pending = true; }

	// The next packet received, oldest first. False when there is none.
	bool readPacket(DavisPacket& out);

	// Settings, applied at the next main(). A new band is calibrated for.
	void setStationActive(uint8_t id, bool active);
	void setBand(davis_band_t band);
	void resync();

	const DavisSchedule& schedule() const { return sched; }
	const davis_sx1276_stats_t& stats() const { return st; }
	bool ready() const { return this->_state >= dsx_plan && this->_state < dsx_error; }
	uint8_t tunedChannel() const { return tuned_channel; }
	const DavisSchedule::Plan& currentPlan() const { return plan_now; }

protected:
	// Where a good packet goes. Here: the ring for readPacket(), counting
	// a drop when it is full. xdavis_sx1276 overrides it.
	virtual void deliver(const DavisPacket& p);

	void onFail() override;

	davis_sx1276_stats_t st = {};

private:
	struct Op { uint8_t reg; uint8_t len; uint8_t v[3]; };
	void opsClear() { op_count = 0; op_pos = 0; }
	void op(uint8_t reg, uint8_t v0) { op3(reg, 1, v0, 0, 0); }
	void op3(uint8_t reg, uint8_t len, uint8_t v0, uint8_t v1, uint8_t v2);
	void queueConfiguration();
	void queueCalibration();		// appended to the queue: standby, the band's middle channel, start
	void queueTune(uint8_t channel);
	void runOps(davis_sx1276_state_t after, uint32_t nowMs);
	void applyPending(uint32_t now);
	void handlePacket(uint32_t nowMs);
	uint8_t rxConfig() const;
	uint32_t clockNow(uint32_t nowMs);
	uint32_t msFor(int32_t ticks) const;

	davis_sx1276_param_t param;
	DavisSchedule sched;
	DavisSchedule::Plan plan_now = {0, 0, -1, false};

	Op ops[kMaxOps];
	uint8_t op_count = 0, op_pos = 0;
	davis_sx1276_state_t after_ops = dsx_plan;
	davis_sx1276_state_t after_cal = dsx_verify_mode;
	uint32_t cal_started = 0;			// ms
	bool cal_pending = false;			// the band changed: calibrate before tuning

	uint8_t reg_buf[2];				// version, image cal, mode, sync word, flags
	uint8_t sig_buf[12];			// RegRssiValue (0x11) .. RegAfcLsb (0x1C)
	uint8_t fifo[kPacketLen];

	bool in_rx = false;
	uint8_t tuned_channel = 0xFF;
	uint32_t last_poll = 0;				// ms
	uint32_t rx_ticks = 0, rx_ms = 0;

	// The packet being received: its signal, read at SyncAddress.
	bool have_signal = false;
	bool signal_late = false;			// read after PayloadReady: then the FIFO
	int16_t sig_rssi = 0;
	int16_t sig_afc = 0;

	volatile bool irq_pending = false;	// an edge on DIO0 or DIO2 since the flags were last read
	volatile bool pr_pending = false;	// DIO0 stamped pr_ticks
	volatile uint32_t pr_ticks = 0;

	iClock* clock_ = nullptr;
	bool clock_changed = false;
	bool have_last_time = false;
	uint32_t last_ms = 0, last_ticks = 0;

	bool band_pending = false, resync_pending = false;
	davis_band_t new_band = davis_band_us;
	uint8_t active_changes = 0;
	uint8_t active_wanted = 0;
	bool schedule_started = false;

	DavisPacket ring[kRing];
	uint8_t ring_head = 0, ring_count = 0;
};

} /* namespace DAVIS */

#include "../src/davis_sx1276.tpp"

#endif /* DAVIS_SX1276_H_ */
