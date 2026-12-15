/*
 * vs1053.h
 *
 *  The VLSI VS1053b audio codec as a player: MP3, Ogg Vorbis, AAC, WMA,
 *  MIDI and WAV files are sent to it as they are, and it decodes them.
 *  Non-blocking, on SensorStateMachine like the sensor drivers.
 *
 *  The chip has two SPI interfaces on one bus, each with its own chip
 *  select: SCI (XCS, its registers) and SDI (XDCS, the data to decode).
 *  The driver is given one iBlockTransport for each (two
 *  SpiBlockTransports on the same SPI handle and bus mutex, with
 *  different chip selects; owned by the application, which keeps them
 *  alive as long as the driver), and the DREQ and XRESET pins through
 *  vs10xx::iPins:
 *
 *      Stm32HalSpiBlockTransport sci(&hspi1, MP3_CS_GPIO_Port, MP3_CS_Pin, spi1Mutex);
 *      Stm32HalSpiBlockTransport sdi(&hspi1, MP3_DCS_GPIO_Port, MP3_DCS_Pin, spi1Mutex);
 *      MyVsPins pins;                                    // DREQ, XRESET
 *      xvs1053 player(vs1053_default_param(&pins), sci, sdi);
 *
 *      player.play(&source);      // an audio::iAudioSource (AudioRing.h)
 *      ... player.takeResult(&r)  // Ended, Stopped, SourceFailed or Fault
 *
 *  The SPI clock: the chip starts at 1.0x XTALI (12.288 MHz on Adafruit's
 *  1381), where SCI reads allow CLKI/7 (1.75 MHz) and writes CLKI/4
 *  (4.5, 7.4.4). The driver doesn't change the bus speed: run the SPI at
 *  1.75 MHz or less (1.25 MHz is 80 MHz / 64 on an L432KC). That carries
 *  about 150 KB/s, plenty for MP3 and Ogg at any bitrate (320 kbit/s is
 *  40 KB/s), not CD-quality WAV (176 KB/s).
 *
 *  Start-up (10.2): XRESET low (if iPins can), DREQ high within kBootMs
 *  (else a soft reset through SCI_MODE when there is no XRESET line), then
 *  SCI_STATUS must give version 4 (0 or 0xFFFF: no chip) and SCI_MODE
 *  SM_SDINEW; then SCI_MODE, SCI_CLOCKF, SCI_VOL and SCI_BASS are written
 *  and CLOCKF and VOL read back, and the extra parameters' version read
 *  (10.11; kept in info(), 3 expected, not checked).
 *
 *  Playing (10.5.1): the file in chunks of 32 bytes, each while DREQ is
 *  high (7.2), XDCS raised after each (7.3.1). At the end: endFillByte
 *  read (X memory 0x1E06), 2052 of it sent, SM_CANCEL set, then 32 more
 *  at a time until SM_CANCEL clears; not cleared after 2048: a software
 *  reset. stop() cancels (10.5.2): SM_CANCEL set, the file sent on (fill
 *  bytes when the source has none ready) and SM_CANCEL read after each
 *  chunk, then 2052 fill bytes; not cleared after 2048 bytes or a second:
 *  a software reset. A software reset is followed by SCI_MODE, CLOCKF,
 *  VOL and BASS written again.
 *
 *  DREQ and SCI (7.4, 9.6): an SCI operation is only started with DREQ
 *  high, and the next transfer only after DREQ is high again. The chip
 *  takes 16 to 40 CLKI cycles to pull DREQ low after an SCI operation, so
 *  right after one, DREQ may still read high. That is harmless for the
 *  registers that take 100 CLKI cycles or less (the next 32 bit SCI or 32
 *  byte SDI transfer, at 1.75 MHz or less, takes longer than that to
 *  finish, and the datasheet only forbids *finishing* one before DREQ is
 *  high). The slow ones (SCI_MODE with SM_RESET, SCI_CLOCKF, SCI_AUDATA,
 *  SCI_AIADDR) wait 2 ms ticks (at least 1 ms) before DREQ is looked at.
 *  At a faster SPI clock that reasoning has to be done again.
 *
 *  Every so often (param.infoPeriodMs) while playing, SCI_HDAT0/1,
 *  SCI_DECODE_TIME and SCI_AUDATA are read into info(): the format, the
 *  bitrate, the sample rate and channels, seconds decoded.
 *
 *  sineTest(n) (10.12.1) resets the chip, sets SM_TESTS and sends the
 *  sine test's 8 bytes; endTest() sends the exit sequence and clears
 *  SM_TESTS. For a first test on a board: no file needed.
 *
 *  Faults (DREQ low longer than param.dreqTimeoutMs, a bus error or
 *  timeout, no chip, a register that doesn't read back) end playback with
 *  Result::Fault, and the chip is started again after kErrorBackoffMs.
 *
 *  Requests (play, stop, setVolume, setBass, sineTest, endTest) may come
 *  from another thread than main()'s, from one thread at a time; the
 *  source given to play() must stay valid until takeResult() has given
 *  its result.
 *
 *  From VLSI's VS1053b datasheet v1.20 (the owner's copy). Not done: SPI
 *  speed changes, VLSI's patches and plugins (the FLAC decoder, real-time
 *  MIDI), recording, fast play, seeking (SS_DO_NOT_JUMP), the
 *  SS_REFERENCE_SEL setting (the firmware clears it on every volume
 *  write, 9.6.2, without VLSI's patch), I2S. Not run on a chip.
 */

#ifndef VS1053_H_
#define VS1053_H_

#include <stddef.h>
#include <stdint.h>
#include <atomic>
#include "iBlockTransport.h"
#include "SensorStateMachine.h"
#include "iAudioSource.h"
#include "Vs1053Regs.h"

namespace vs10xx {

// The pins that aren't the SPI bus. Implemented per platform; the driver
// holds a pointer to it, which must outlive the driver.
class iPins {
public:
	virtual ~iPins() {}
	// DREQ is high: the chip takes 32 bytes of SDI data or an SCI operation.
	virtual bool dreq() const = 0;
	// Drive XRESET low (true) or let it go (false). Without it, start-up is
	// a software reset.
	virtual bool canReset() const { return false; }
	virtual void reset(bool asserted) { (void)asserted; }
};

// The two chip selects as one "transport" for SensorStateMachine:
// isBusy() and lastOpFailed() are those of whichever was used last.
class Bus {
public:
	Bus(iBlockTransport& sci, iBlockTransport& sdi) : _sci(sci), _sdi(sdi), _last(&sci) {}
	bool isBusy() const { return _last->isBusy(); }
	bool lastOpFailed() const { return _last->lastOpFailed(); }

protected:
	bool sciWrite(uint8_t reg, uint16_t value);
	bool sciRead(uint8_t reg);          // the word lands in sciValue()
	uint16_t sciValue() const { return (uint16_t)((_rx[0] << 8) | _rx[1]); }
	bool sdiWrite(const uint8_t* data, size_t len);

private:
	iBlockTransport& _sci;
	iBlockTransport& _sdi;
	iBlockTransport* _last;
	uint8_t _hdr[2] = {0, 0};
	uint8_t _tx[2] = {0, 0};
	uint8_t _rx[2] = {0, 0};
};

// How a play() ended.
enum class Result : uint8_t {
	None,          // nothing has ended since the last takeResult()
	Ended,         // the whole file was played
	Stopped,       // stop()
	SourceFailed,  // the source said failed(); what it gave was played
	Fault,         // the chip or the bus failed; it is being started again
};

enum class Format : uint8_t { None, Mp3, Mp2, Mp1, Ogg, Wav, AacAdts, AacAdif, AacM4a, Wma, Midi, Unknown };

// Why the driver last went to its error state.
enum class Fault : uint8_t {
	None,
	Bus,             // a transfer failed or didn't land in time
	NoBoot,          // DREQ didn't rise after a reset
	NoChip,          // SCI_STATUS read 0x0000 or 0xFFFF
	WrongChip,       // SS_VER isn't 4
	ModeWrong,       // SM_SDINEW clear after a reset
	ConfigMismatch,  // CLOCKF or VOL didn't read back
	DreqStuck,       // DREQ low longer than param.dreqTimeoutMs
};

struct Info {
	Format   format;
	uint16_t hdat0, hdat1, audata;
	uint16_t decodeTimeS;   // SCI_DECODE_TIME, seconds
	uint32_t sampleRate;    // from SCI_AUDATA (bits 15:1 are half of it)
	uint8_t  channels;
	uint16_t kbps;          // MPEG: from the frame header; others: SCI_HDAT0 x 8 / 1000
	uint16_t paramVersion;  // the extra parameters' version (10.11), 3 on a VS1053b
};

// What SCI_HDAT0/1 say (9.6.9). Kept apart for the test.
void decodeHeader(uint16_t hdat0, uint16_t hdat1, Format* format, uint16_t* kbps, uint32_t* mpegRate);

struct Stats {
	uint32_t starts;        // start-ups that reached idle
	uint32_t plays, ended, stopped, sourceFailed, faults;
	uint32_t chunks;        // SDI transfers
	uint32_t bytes;         // file bytes sent (wraps)
	uint32_t fillBytes;     // endFillByte bytes sent
	uint32_t starved;       // times the source had nothing ready with the chip wanting data
	uint32_t softResets;    // SM_CANCEL didn't clear
	uint32_t sciOps;
};

} // namespace vs10xx

typedef enum vs1053_state_t {
	vs1053_init = 0,
	vs1053_reset_hold,   // XRESET low
	vs1053_boot_wait,    // waiting for DREQ to rise
	vs1053_ops,          // the queued SCI operations, one each, DREQ high first
	vs1053_ops_wait,
	vs1053_ops_dreq,     // DREQ high again after one
	vs1053_idle,
	vs1053_run,          // playing or testing: the next transfer
	vs1053_sdi_wait,
	vs1053_error
} vs1053_state_t;

typedef struct vs1053_param_t {
	vs10xx::iPins* pins;     // required
	uint16_t clockf;          // SCI_CLOCKF; 0x8800 (3.5x, +1.0x) for a 12.288 MHz crystal
	uint8_t  volLeft;         // attenuation, 0.5 dB steps (0 loudest, 254 silent)
	uint8_t  volRight;
	uint16_t bass;            // SCI_BASS (9.6.3), 0 off
	uint16_t modeBits;        // more SCI_MODE bits (SM_LAYER12, SM_DIFF, EarSpeaker); SM_SDINEW always
	uint32_t infoPeriodMs;    // how often info() is read while playing
	uint32_t dreqTimeoutMs;   // DREQ low longer than this is a fault
	uint8_t  pollMs;          // how long to sleep while DREQ is low or the source empty
} vs1053_param_t;

inline vs1053_param_t vs1053_default_param(vs10xx::iPins* pins) {
	vs1053_param_t p;
	p.pins = pins;
	p.clockf = vs10xx::kClockfRecommended;
	p.volLeft = 40;   // -20 dB: Adafruit's example's level, gentle on headphones
	p.volRight = 40;
	p.bass = 0;
	p.modeBits = 0;
	p.infoPeriodMs = 1000;
	p.dreqTimeoutMs = 2000;
	p.pollMs = 1;
	return p;
}

class vs1053 : public SensorStateMachine<vs10xx::Bus, vs1053_state_t> {
	using Base = SensorStateMachine<vs10xx::Bus, vs1053_state_t>;

public:
	static constexpr uint32_t kBusTimeoutMs = 100;
	static constexpr uint32_t kSciDreqMs = 100;       // DREQ back high after an SCI operation
	static constexpr uint32_t kSlowOpMs = 2;          // ticks to wait before looking, after a slow one
	static constexpr uint32_t kErrorBackoffMs = 1000;
	static constexpr uint32_t kIdleSleepMs = 100;
	static constexpr uint8_t  kDreqSpins = 8;          // DREQ re-checks before sleeping
	static constexpr uint8_t  kMaxOps = 12;

	vs1053(const vs1053_param_t& param, iBlockTransport& sci, iBlockTransport& sdi);

	void main(uint32_t nowMs);

	// ---- requests: false if not taken now ----
	// Start playing src (idle only).
	bool play(audio::iAudioSource* src);
	// Cancel playback (10.5.2); the result is Stopped.
	bool stop();
	// Volume, 0.5 dB steps of attenuation (0..254). Applied when running.
	bool setVolume(uint8_t left, uint8_t right);
	bool setBass(uint16_t bass);
	// The sine test (10.12.1): n's bits 7:5 the sample rate, 4:0 the step
	// (vs10xx::sineTestHz()). Idle only; the chip is reset first.
	bool sineTest(uint8_t n);
	bool endTest();

	// ---- state ----
	// Started, nothing playing or testing, no request waiting (a volume
	// write in progress doesn't count: the request is taken after it).
	bool ready() const { return _up.load() && _phase.load() == Phase::Idle && _req.load() == Req::None; }
	bool playing() const { const Phase p = _phase.load(); return p >= Phase::Playing && p <= Phase::Recover; }
	bool testing() const { const Phase p = _phase.load(); return p == Phase::Sine || p == Phase::SineEnd; }
	bool takeResult(vs10xx::Result* r);
	const vs10xx::Info& info() const { return _info; }
	const vs10xx::Stats& stats() const { return _stats; }
	vs10xx::Fault lastFault() const { return _fault; }
	uint8_t endFillByte() const { return (uint8_t)_fill; }

	// From DREQ's rising edge (interrupt), where it is wired to one: wakes
	// the thread in xvs1053. Optional: DREQ is polled anyway.
	void onDreqFromIsr() { wake(); }

protected:
	// Called when there is work for the thread (a request, DREQ rising).
	// xvs1053 sets its thread flag.
	virtual void wake() {}
	// Requests waiting, for xvs1053's sleep().
	bool workPending() const { return _req.load() != Req::None || _volPending.load() || _bassPending.load(); }

	void onFail() override;

private:
	enum class Req : uint8_t { None, Play, Stop, Sine, EndTest };
	bool request(Req r);
	enum class Phase : uint8_t { Idle, Playing, EndFill, EndCancel, Cancel, Tail, Recover, Sine, SineEnd };
	enum class Out : uint8_t { File, Fill, Test };
	enum class After : uint8_t { Startup, Config, Idle, Run, Info, CancelCheck, FillRead, Recovered, SineStart };
	enum class OpKind : uint8_t { Write, Read };
	struct Op { OpKind kind; uint8_t reg; uint16_t value; uint16_t* out; bool slow; };

	void queueWrite(uint8_t reg, uint16_t value);
	void queueRead(uint8_t reg, uint16_t* out);
	void runOps(After after, uint32_t nowMs);
	void afterOps(uint32_t nowMs);
	void queuePending();   // volume and bass, if asked for
	void startRun(uint32_t nowMs);
	void prepareChunk(uint32_t nowMs);
	void chunkLanded(uint32_t nowMs);
	bool waitDreq(uint32_t nowMs);
	void finish(vs10xx::Result r, uint32_t nowMs);
	void softReset(vs10xx::Result r, uint32_t nowMs);
	void fault(vs10xx::Fault f, uint32_t nowMs);
	bool dreqHigh(bool spin) const;
	uint16_t baseMode() const;
	uint16_t volWord() const { return (uint16_t)((_volL << 8) | _volR); }
	void updateInfo();

	vs1053_param_t _p;
	std::atomic<Req> _req{Req::None};
	audio::iAudioSource* volatile _reqSrc = nullptr;
	std::atomic<bool> _volPending{false};
	std::atomic<bool> _bassPending{false};
	volatile uint8_t _volL, _volR;
	volatile uint16_t _bass;
	volatile uint8_t _sineN = 0;
	bool _sinePending = false;

	Op _ops[kMaxOps];
	uint8_t _opCount = 0, _opIndex = 0;
	After _after = After::Idle;

	std::atomic<Phase> _phase{Phase::Idle};
	std::atomic<bool> _up{false};   // started (reached idle) since the last reset or fault
	audio::iAudioSource* _src = nullptr;
	vs10xx::Result _pendingResult = vs10xx::Result::None;
	std::atomic<vs10xx::Result> _result{vs10xx::Result::None};
	vs10xx::Fault _fault = vs10xx::Fault::None;
	vs10xx::Fault _faultCause = vs10xx::Fault::None;

	uint8_t  _chunk[vs10xx::kSdiChunk];
	uint8_t  _outLen = 0;        // bytes in _chunk waiting to go (or in flight)
	Out      _outKind = Out::File;
	bool     _needModeCheck = false;
	bool     _starving = false;
	uint16_t _fillLeft = 0;
	uint16_t _cancelBytes = 0;
	uint32_t _cancelStart = 0;
	uint32_t _infoDue = 0;
	uint32_t _dreqLowSince = 0;
	bool     _dreqLow = false;

	uint16_t _status = 0, _mode = 0, _rbClock = 0, _rbVol = 0, _cfgVol = 0, _fill = 0;
	uint16_t _hdat0 = 0, _hdat1 = 0, _dtime = 0, _audata = 0, _pver = 0;
	bool     _hwReset = false;

	vs10xx::Info  _info;
	vs10xx::Stats _stats;
};

#endif /* VS1053_H_ */
