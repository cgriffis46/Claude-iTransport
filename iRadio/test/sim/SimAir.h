/*
 * SimAir.h
 *
 * For the iRadio host tests: the air that simulated LoRa radios share,
 * whatever chip they are (SimSX1276.h's Sx1276, SimSX126x.h's Sx126x).
 *
 * A transmission takes its time on air (LoRaPhy's formula). Another
 * radio receives it if it was in RX when the packet began, or entered RX
 * while enough of the preamble was left to lock on (kLockSymbols of the
 * preamble's 8 + 4.25 symbols: an approximation, the same minimum
 * LoRaMac-node assumes), and stays in RX without retuning until it ends,
 * with the same spreading factor, bandwidth, low data rate setting and
 * sync word, the matching I/Q polarity, and a frequency within an eighth
 * of the bandwidth (an SX1276 tunes in 61 Hz steps, an SX126x in 0.95 Hz
 * steps: the same channel lands a few Hz apart). Sync words are compared
 * in the SX126x's two-byte form; an SX1276's one byte s is
 * (s & 0xF0 | 4, (s & 0x0F) << 4 | 4), so 0x12 is 0x1424.
 */
#pragma once
#include <cstdint>
#include <functional>
#include <vector>
#include "LoRaPhy.h"

namespace sim {

struct Air;

// One simulated radio, as the air sees it.
struct Radio {
	// A packet sent: what was on the air, and how.
	struct Sent {
		std::vector<uint8_t> data;
		uint32_t freqHz = 0;
		uint8_t sf = 7, bw = 7;        // bw: a lora::Bw code
		uint8_t paConfig = 0, paDac = 0;   // SX1276: RegPaConfig, RegPaDac
		int8_t powerDbm = 0;           // SX126x: SetTxParams' power
		bool invertIq = false, crc = true, ldro = false;
		uint16_t syncWord = 0;         // the SX126x's two-byte form
		uint32_t start = 0, end = 0;
		uint16_t preamble = 8;
	};
	std::vector<Sent> sent;
	int received = 0, timeouts = 0;

	uint32_t now = 0;
	uint32_t gen = 0;           // counts mode and tuning changes: a packet being received is lost
	struct Incoming { bool on = false; uint32_t gen = 0; bool collided = false; uint32_t headerAt = 0; bool header = false; } incoming;
	Air* air = nullptr;

	virtual ~Radio() {}
	virtual bool inRx() const = 0;
	virtual uint32_t freqHz() const = 0;
	virtual uint8_t sf() const = 0;
	virtual uint8_t bw() const = 0;         // a lora::Bw code
	virtual bool ldro() const = 0;
	virtual uint16_t syncWord() const = 0;  // the SX126x's two-byte form
	virtual bool rxIqMatches(bool txInverted) const = 0;
	virtual void deliver(const Sent& p) = 0; // the end of a packet this radio locked onto

	static uint16_t syncWordFromByte(uint8_t s) {
		return (uint16_t)((((s & 0xF0) | 0x04) << 8) | (((s & 0x0F) << 4) | 0x04));
	}
};

// The air: every radio, and the packets on it.
struct Air {
	std::vector<Radio*> radios;
	struct OnAir { Radio* from; Radio::Sent p; std::vector<Radio*> listeners; };
	std::vector<OnAir> flying;
	// A gateway: hears every packet whole when it ends, whatever its
	// channel or spreading factor (it filters for itself), collisions aside.
	std::function<void(const Radio& from, const Radio::Sent& p)> sniff;
	// Who hears whom (unset: everyone hears everyone).
	std::function<bool(const Radio& from, const Radio& to)> inRange;

	void add(Radio& r) { radios.push_back(&r); r.air = this; }

	// The header IRQ goes up once the preamble (+ 4.25 symbols of sync)
	// and the explicit header (taken as 8 symbols) have been heard.
	static void armHeader(Radio& r, const Radio::Sent& p) {
		const uint64_t us = (uint64_t)lora::symbolUs(p.sf, (lora::Bw)p.bw) * (4u * p.preamble + 17u + 32u) / 4u;
		r.incoming.headerAt = p.start + (uint32_t)((us + 999) / 1000);
		r.incoming.header = false;
	}

	static constexpr uint32_t kLockSymbols = 6;   // of preamble a receiver needs to lock on
	// A radio just entered RX: a packet already under way can still be
	// caught while kLockSymbols of its preamble (programmed + 4.25) are left.
	void catchUp(Radio& r) {
		for (OnAir& a : flying) {
			if (a.from == &r || !matches(a.p, r) || r.incoming.on) continue;
			if (inRange && !inRange(*a.from, r)) continue;
			const uint32_t symUs = lora::symbolUs(a.p.sf, (lora::Bw)a.p.bw);
			const uint32_t lateUs = (uint32_t)((uint64_t)symUs * (8 * 4 + 17 - 4 * kLockSymbols) / 4);   // (8 + 4.25 - 6) symbols
			if ((r.now - a.p.start) * 1000u > lateUs) continue;
			r.incoming.on = true;
			r.incoming.gen = r.gen;
			r.incoming.collided = false;
			armHeader(r, a.p);
			a.listeners.push_back(&r);
		}
	}

	static bool matches(const Radio::Sent& p, const Radio& rx) {
		const uint32_t f = rx.freqHz();
		const uint32_t df = f > p.freqHz ? f - p.freqHz : p.freqHz - f;
		return rx.inRx() && df <= lora::bandwidthHz((lora::Bw)p.bw) / 8 && rx.sf() == p.sf && rx.bw() == p.bw &&
		       rx.ldro() == p.ldro && rx.syncWord() == p.syncWord && rx.rxIqMatches(p.invertIq);
	}
	void start(Radio& from, const Radio::Sent& p) {
		OnAir a{&from, p, {}};
		for (Radio* r : radios) {
			if (r == &from || !matches(p, *r)) continue;
			if (inRange && !inRange(from, *r)) continue;
			if (r->incoming.on) { r->incoming.collided = true; continue; }
			r->incoming.on = true;
			r->incoming.gen = r->gen;
			r->incoming.collided = false;
			armHeader(*r, p);
			a.listeners.push_back(r);
		}
		flying.push_back(a);
	}
	void tick(uint32_t now) {
		for (Radio* r : radios) r->now = now;   // a delivery's interrupt is stamped with this ms
		for (size_t i = 0; i < flying.size();) {
			if ((int32_t)(now - flying[i].p.end) < 0) { ++i; continue; }
			if (sniff) sniff(*flying[i].from, flying[i].p);
			for (Radio* r : flying[i].listeners) {
				if (r->incoming.on && r->incoming.gen == r->gen && !r->incoming.collided && r->inRx()) r->deliver(flying[i].p);
				r->incoming.on = false;
			}
			flying.erase(flying.begin() + (long)i);
		}
	}
};

} // namespace sim
