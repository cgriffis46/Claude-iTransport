/*
 * iAudioSource.h
 *
 *  Where a decoder's compressed audio comes from (an MP3 or Ogg file, a
 *  stream). The player calls read() from its own thread and never waits
 *  in it: a source that has nothing ready says 0, and the player tries
 *  again later. A file on an SD card, whose reads do wait, is read by a
 *  thread of its own into an AudioRing (AudioRing.h), which is the
 *  source the player is given.
 */

#ifndef I_AUDIO_SOURCE_H_
#define I_AUDIO_SOURCE_H_

#include <stddef.h>
#include <stdint.h>

namespace audio {

class iAudioSource {
public:
	virtual ~iAudioSource() {}

	// Copies up to max bytes into buf and returns how many. 0 when
	// nothing is ready now (look at ended() and failed() then). Never
	// waits.
	virtual size_t read(uint8_t* buf, size_t max) = 0;

	// Every byte has been read and no more will come.
	virtual bool ended() const = 0;

	// The source broke (a card read failed): no more will come.
	virtual bool failed() const { return false; }
};

// A whole file already in memory (a sound in flash, a test buffer).
class MemoryAudioSource : public iAudioSource {
public:
	MemoryAudioSource(const uint8_t* data, size_t len) : _data(data), _len(len) {}

	size_t read(uint8_t* buf, size_t max) override {
		size_t n = _len - _pos;
		if (n > max) n = max;
		for (size_t i = 0; i < n; ++i) buf[i] = _data[_pos + i];
		_pos += n;
		return n;
	}
	bool ended() const override { return _pos >= _len; }
	void rewind() { _pos = 0; }
	size_t position() const { return _pos; }

private:
	const uint8_t* _data;
	size_t _len;
	size_t _pos = 0;
};

} // namespace audio

#endif /* I_AUDIO_SOURCE_H_ */
