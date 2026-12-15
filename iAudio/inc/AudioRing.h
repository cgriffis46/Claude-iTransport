/*
 * AudioRing.h
 *
 *  An iAudioSource filled by another thread: one producer (the thread
 *  that reads the file, and may wait on the card) and one consumer (the
 *  player). N bytes, a power of two; nothing allocated. The indices are
 *  atomics, loaded and stored only (no read-modify-write), so it needs no
 *  lock and no libatomic on a Cortex-M.
 *
 *      audio::AudioRing<4096> ring;
 *      // reader thread:  while (n = f_read(...)) ring.write(buf, n) (waiting while full);
 *      //                 then ring.finish(), or ring.fail() on an error
 *      // player:         player.play(&ring);
 *
 *  reset() starts a new file; call it only while neither side uses it.
 */

#ifndef AUDIO_RING_H_
#define AUDIO_RING_H_

#include <atomic>
#include <stddef.h>
#include <stdint.h>
#include "iAudioSource.h"

namespace audio {

template <size_t N>
class AudioRing : public iAudioSource {
	static_assert(N >= 64 && (N & (N - 1)) == 0, "AudioRing: N must be a power of two, 64 or more");

public:
	// ---- producer ----
	size_t space() const {
		return N - (size_t)(_head.load(std::memory_order_relaxed) - _tail.load(std::memory_order_acquire));
	}

	// Copies as much of data as fits; returns how much.
	size_t write(const uint8_t* data, size_t len) {
		const uint32_t head = _head.load(std::memory_order_relaxed);
		size_t n = N - (size_t)(head - _tail.load(std::memory_order_acquire));
		if (n > len) n = len;
		for (size_t i = 0; i < n; ++i) _buf[(head + i) & (N - 1)] = data[i];
		_head.store(head + (uint32_t)n, std::memory_order_release);
		return n;
	}

	// No more bytes will be written (the end of the file).
	void finish() { _done.store(true, std::memory_order_release); }
	// The producer broke: what is in the ring is still read, then failed().
	void fail() { _broken.store(true, std::memory_order_release); finish(); }

	// ---- consumer (iAudioSource) ----
	size_t available() const {
		return (size_t)(_head.load(std::memory_order_acquire) - _tail.load(std::memory_order_relaxed));
	}

	size_t read(uint8_t* buf, size_t max) override {
		const uint32_t tail = _tail.load(std::memory_order_relaxed);
		size_t n = (size_t)(_head.load(std::memory_order_acquire) - tail);
		if (n > max) n = max;
		for (size_t i = 0; i < n; ++i) buf[i] = _buf[(tail + i) & (N - 1)];
		_tail.store(tail + (uint32_t)n, std::memory_order_release);
		return n;
	}

	// done is loaded before the count: a write followed by finish() can't
	// look ended with its bytes unread.
	bool ended() const override {
		return _done.load(std::memory_order_acquire) && available() == 0;
	}
	bool failed() const override {
		return _broken.load(std::memory_order_acquire) && available() == 0;
	}

	// ---- either, while neither side is using it ----
	void reset() {
		_head.store(0, std::memory_order_relaxed);
		_tail.store(0, std::memory_order_relaxed);
		_done.store(false, std::memory_order_relaxed);
		_broken.store(false, std::memory_order_release);
	}

private:
	uint8_t _buf[N];
	std::atomic<uint32_t> _head{0};  // written by the producer
	std::atomic<uint32_t> _tail{0};  // written by the consumer
	std::atomic<bool> _done{false};
	std::atomic<bool> _broken{false};
};

} // namespace audio

#endif /* AUDIO_RING_H_ */
