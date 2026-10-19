/*
 * SimCanBus.h
 *
 *  A simulated CAN bus for the host tests, and the node interface the
 *  simulated controllers (SimMcp2515.h's Mcp2515, the bxCAN under
 *  test/stm32) implement to join it.
 *
 *  On every advance() the pending frames are arbitrated (identifier, then
 *  standard before extended, data before remote), a frame takes its
 *  unstuffed bit count on the bus, and is acknowledged if another node
 *  that acknowledges is there at the same bit rate. Errors, simplified: no
 *  ACK costs the sender (the controller decides how much), a frame
 *  disturbed by an acknowledging node at another bit rate or by injected
 *  noise costs the sender and each receiver. Frames can also be put on the
 *  bus by the test itself (rawQueue).
 */

#ifndef SIM_CAN_BUS_H_
#define SIM_CAN_BUS_H_

#include <stdint.h>
#include <string.h>
#include <vector>

namespace sim {

class CanBus;

// A frame a node wants to send: buf is the node's own buffer number.
struct TxFrame { int buf; uint32_t id; bool ext, rtr; uint8_t dlc; uint8_t data[8]; };

class CanNode {
public:
	virtual ~CanNode() {}
	CanBus* bus = nullptr;
	virtual uint32_t bitrate() const = 0;
	virtual bool onBus() const = 0;       // hears frames (normal or listen-only, not bus-off)
	virtual bool acks() const = 0;        // acknowledges, and flags errors (normal mode)
	virtual bool loopback() const = 0;    // its frames come back to it and never reach the bus
	virtual bool pendingTx(TxFrame* f) const = 0;   // the frame it would send next, if it may send
	virtual void txDone(int buf) = 0;
	virtual void txError(int buf, bool ackError) = 0;
	virtual void lostArbitration(int buf) = 0;
	virtual void rxError() = 0;
	virtual void receive(uint32_t id, bool ext, bool rtr, uint8_t dlc, const uint8_t* data) = 0;
	virtual void tick(uint64_t us) = 0;
};

// The bus: chips joined, frames arbitrated and timed.
class CanBus {
public:
	void attach(CanNode& c) { chips.push_back(&c); c.bus = this; }
	int noise = 0;              // the next n frames are destroyed
	uint32_t frames = 0, errorFrames = 0;
	// Frames put on the bus by the test itself (another node, not a chip):
	// sent at bitrate with an ACK from whoever is listening.
	struct Raw { uint32_t id; bool ext, rtr; uint8_t dlc; uint8_t data[8]; uint32_t bitrate; };
	std::vector<Raw> rawQueue;

	static uint32_t bits(bool ext, bool rtr, uint8_t dlc) {
		const uint32_t n = rtr ? 0 : (dlc > 8 ? 8 : dlc);
		return (ext ? 67u : 47u) + 8u * n;   // unstuffed, with the 3 bit intermission
	}

	void advance(uint64_t toUs) {
		for (CanNode* c : chips) c->tick(toUs);
		while (true) {
			if (busyUntil > toUs) return;
			const uint64_t start = busyUntil > lastUs ? busyUntil : lastUs;
			if (!startFrame(start)) { busyUntil = toUs; break; }
		}
		lastUs = toUs;
	}

private:
	struct Cand { CanNode* chip; TxFrame f; bool raw; size_t rawIdx; uint32_t rate; };

	static bool before(const Cand& a, const Cand& b) {
		// Arbitration: the base identifier, then a standard frame before an
		// extended one with the same base, then the rest, data before remote.
		const uint32_t ab = a.f.ext ? a.f.id >> 18 : a.f.id, bb = b.f.ext ? b.f.id >> 18 : b.f.id;
		if (ab != bb) return ab < bb;
		if (a.f.ext != b.f.ext) return !a.f.ext;
		if (a.f.ext && a.f.id != b.f.id) return a.f.id < b.f.id;
		return !a.f.rtr && b.f.rtr;
	}

	// One frame from start: true if one went (or was destroyed).
	bool startFrame(uint64_t start) {
		std::vector<Cand> cands;
		for (CanNode* c : chips) {
			Cand k; k.chip = c; k.raw = false; k.rawIdx = 0; k.rate = c->bitrate();
			if (c->pendingTx(&k.f)) {
				if (c->loopback()) {       // loopback: never on the bus
					c->txDone(k.f.buf);
					c->receive(k.f.id, k.f.ext, k.f.rtr, k.f.dlc, k.f.data);
					return true;
				}
				cands.push_back(k);
			}
		}
		if (!rawQueue.empty()) {
			Cand k; k.chip = nullptr; k.raw = true; k.rawIdx = 0; k.rate = rawQueue[0].bitrate;
			k.f.buf = -1; k.f.id = rawQueue[0].id; k.f.ext = rawQueue[0].ext; k.f.rtr = rawQueue[0].rtr;
			k.f.dlc = rawQueue[0].dlc; memcpy(k.f.data, rawQueue[0].data, 8);
			cands.push_back(k);
		}
		if (cands.empty()) return false;
		Cand w = cands[0];
		for (const Cand& c : cands) if (before(c, w)) w = c;
		for (const Cand& c : cands) if (c.chip && c.chip != w.chip) c.chip->lostArbitration(c.f.buf);
		const uint32_t rate = w.rate ? w.rate : 1;
		busyUntil = start + (uint64_t)bits(w.f.ext, w.f.rtr, w.f.dlc) * 1000000ull / rate + 1;
		++frames;

		// Who hears it, who acknowledges, who is at the wrong rate.
		bool ack = false, disturbed = noise > 0;
		if (noise > 0) --noise;
		for (CanNode* c : chips) {
			if (c == w.chip || !c->onBus()) continue;
			if (c->bitrate() != w.rate) { if (c->acks()) disturbed = true; continue; }
			if (c->acks()) ack = true;
		}
		if (w.raw) ack = true;   // the test's node is acknowledged by its own peers
		if (disturbed) {
			++errorFrames;
			if (w.chip) w.chip->txError(w.f.buf, false);
			for (CanNode* c : chips) if (c != w.chip && c->acks()) c->rxError();
			if (w.raw) rawQueue.erase(rawQueue.begin());   // the raw node gives up (keeps tests simple)
			return true;
		}
		if (!ack) {
			++errorFrames;
			w.chip->txError(w.f.buf, true);
			return true;
		}
		if (w.chip) w.chip->txDone(w.f.buf);
		else rawQueue.erase(rawQueue.begin());
		for (CanNode* c : chips) {
			if (c == w.chip || !c->onBus() || c->bitrate() != w.rate) continue;
			c->receive(w.f.id, w.f.ext, w.f.rtr, w.f.dlc, w.f.data);
		}
		return true;
	}

	std::vector<CanNode*> chips;
	uint64_t busyUntil = 0, lastUs = 0;
};

} // namespace sim

#endif /* SIM_CAN_BUS_H_ */
