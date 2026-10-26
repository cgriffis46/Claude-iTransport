/*
 * BxCanTiming.h
 *
 *  Bit timing for ST's bxCAN (the CAN controller of the STM32F1/F2/F4/F7/L4
 *  and others), from the CAN kernel clock (PCLK1). Pure logic, no HAL.
 *
 *  A bit is SyncSeg (1 TQ) + BS1 + BS2, a time quantum is BRP / PCLK1. The
 *  limits are the BTR register's fields as ST's HAL checks them
 *  (stm32l4xx_hal_can.h, IS_CAN_PRESCALER/BS1/BS2/SJW): BRP 1..1024, BS1
 *  1..16, BS2 1..8, SJW 1..4. Further kept here, from general knowledge of
 *  CAN bit timing: 8..25 TQ a bit, BS2 at least 2 TQ (the information
 *  processing time), the sample point at or after the middle (BS1 + 1 >=
 *  BS2), SJW 1.
 */

#ifndef BXCAN_TIMING_H_
#define BXCAN_TIMING_H_

#include <stdint.h>

namespace bxcan {

struct Timing {
	uint16_t prescaler;   // BRP, 1..1024
	uint8_t  bs1;         // 1..16
	uint8_t  bs2;         // 2..8
	uint8_t  sjw;         // 1..4
	uint16_t tq() const { return (uint16_t)(1 + bs1 + bs2); }
	uint16_t samplePoint() const { return (uint16_t)(1000u * (1u + bs1) / tq()); }   // permille
	// The BTR fields, as HAL_CAN_Init writes them (CAN_InitTypeDef's
	// SyncJumpWidth, TimeSeg1 and TimeSeg2 are already in place).
	uint32_t btrSjw() const { return (uint32_t)(sjw - 1) << 24; }
	uint32_t btrBs1() const { return (uint32_t)(bs1 - 1) << 16; }
	uint32_t btrBs2() const { return (uint32_t)(bs2 - 1) << 20; }
};

// The exact bit rate with the sample point nearest samplePointPermille:
// of the prescalers that give a whole number of TQ, 8 to 25, in a bit, the
// one whose sample point is nearest (on a tie, the most TQ). False if
// pclkHz can't make the bit rate exactly.
inline bool computeTiming(uint32_t pclkHz, uint32_t bitrate, uint16_t samplePointPermille, Timing* t) {
	if (bitrate == 0 || pclkHz == 0 || samplePointPermille < 500 || samplePointPermille > 950) return false;
	bool found = false;
	uint32_t bestErr = 0;
	for (uint32_t brp = 1; brp <= 1024; ++brp) {
		const uint64_t div = (uint64_t)brp * bitrate;
		if (pclkHz % div != 0) continue;
		const uint32_t n = (uint32_t)(pclkHz / div);
		if (n < 8 || n > 25) continue;
		uint32_t bs2 = (n * (1000u - samplePointPermille) + 500u) / 1000u;
		if (bs2 < 2) bs2 = 2;
		if (bs2 > 8) bs2 = 8;
		const uint32_t bs1 = n - 1 - bs2;
		if (bs1 < 1 || bs1 > 16 || bs1 + 1 < bs2) continue;
		const uint32_t sp = 1000u * (1u + bs1) / n;
		const uint32_t err = sp > samplePointPermille ? sp - samplePointPermille : samplePointPermille - sp;
		if (found && err >= bestErr) continue;   // smaller prescalers (more TQ) win ties
		found = true;
		bestErr = err;
		t->prescaler = (uint16_t)brp;
		t->bs1 = (uint8_t)bs1;
		t->bs2 = (uint8_t)bs2;
		t->sjw = 1;
	}
	return found;
}

} // namespace bxcan

#endif /* BXCAN_TIMING_H_ */
