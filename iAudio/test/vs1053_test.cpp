// vs1053_test: the vs1053 player against a simulated VS1053b
// (test/sim/SimVs1053.h), over bare transports and over two of
// itransport's real SpiBlockTransports on one SPI bus.
//
// From iAudio/test:
//   g++ -std=gnu++17 -Wall -Wextra -I../inc -I../vs1053/inc -Isim -Istub -I../../iTransport/itransport/inc -I../../isensor/inc vs1053_test.cpp ../vs1053/src/vs1053.cpp ../../iTransport/itransport/src/BusTransport.cpp ../../iTransport/itransport/src/SpiBlockTransport.cpp ../../iTransport/itransport/src/DebugLog.cpp -o vs1053_test

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <vector>
#include <functional>
#include "SimVs1053.h"
#include "AudioRing.h"
#include "xvs1053.h"

using namespace sim;
using vs10xx::Result;
using vs10xx::Format;
using vs10xx::Fault;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// ---- files ----
static uint32_t g_seed = 12345;
static uint8_t rnd() { g_seed = g_seed * 1103515245u + 12345u; return (uint8_t)(g_seed >> 16); }

// MPEG-1 layer III frames: FF FB, then bitrate index, 44.1 kHz, no padding,
// joint stereo; the rest made up.
static std::vector<uint8_t> makeMp3(uint8_t brIndex, size_t bytes) {
	std::vector<uint8_t> f(bytes);
	for (auto& b : f) b = rnd();
	f[0] = 0xFF; f[1] = 0xFB; f[2] = (uint8_t)(brIndex << 4); f[3] = 0x44;
	return f;
}
static std::vector<uint8_t> makeOgg(size_t bytes) {
	std::vector<uint8_t> f(bytes);
	for (auto& b : f) b = rnd();
	memcpy(f.data(), "OggS", 4);
	return f;
}

// ---- a rig: a chip, its pins, two transports and the driver ----
class TestVs : public vs1053 {
public:
	TestVs(const vs1053_param_t& p, iBlockTransport& a, iBlockTransport& b, Vs1053& c) : vs1053(p, a, b), chip(c) {}
	Vs1053& chip;
	uint32_t sleeps = 0;
	uint32_t wakes = 0;
	using vs1053::state;
protected:
	void sleep(uint32_t ms) override { ++sleeps; chip.advanceUs((uint64_t)ms * 1000u); }
	void wake() override { ++wakes; }
};

template <typename TBus>
struct Rig {
	Vs1053 chip;
	Vs1053Pins pins;
	TBus sci, sdi;
	TestVs drv;
	uint32_t msOffset = 0;
	uint64_t loopNs = 3000;   // the driver thread's own time round its loop

	explicit Rig(bool resetWired = true, vs1053_param_t* p = nullptr)
		: pins(chip, resetWired), sci(makeBus(false)), sdi(makeBus(true)),
		  drv(p ? *p : vs1053_default_param(&pins), sci, sdi, chip) {}

	TBus makeBus(bool data);

	uint32_t now() const { return (uint32_t)(chip.nowNs / 1000000u) + msOffset; }
	void step() { chip.advanceNs(loopNs); drv.main(now()); }
	bool runUntil(const std::function<bool()>& done, uint32_t maxMs) {
		const uint64_t end = chip.nowNs + (uint64_t)maxMs * 1000000u;
		while (chip.nowNs < end) {
			if (done()) return true;
			step();
		}
		return done();
	}
	bool idle() { return runUntil([&] { return drv.ready(); }, 1000); }
	Result waitResult(uint32_t maxMs) {
		Result r = Result::None;
		runUntil([&] { return drv.takeResult(&r); }, maxMs);
		return r;
	}
	bool clean() const {
		return chip.early == 0 && chip.sciWhileLow == 0 && chip.overflows == 0 && chip.tooFast == 0 &&
		       chip.badSci == 0 && chip.modeErrors == 0 && chip.bothSelected == 0 && chip.longSdi == 0 &&
		       chip.beforeBoot == 0;
	}
};

template <> VsBus Rig<VsBus>::makeBus(bool data) { return VsBus(chip, data); }
static int g_handle;
template <> VsSpi Rig<VsSpi>::makeBus(bool data) { return VsSpi(chip, data, &g_handle); }

// What the chip took over SDI for one file: the file, then only fill.
static bool fileThenFill(const std::vector<uint8_t>& in, size_t from, const std::vector<uint8_t>& file, uint8_t fill, size_t* fillCount) {
	if (in.size() < from + file.size()) return false;
	if (memcmp(in.data() + from, file.data(), file.size()) != 0) return false;
	size_t n = 0;
	for (size_t i = from + file.size(); i < in.size(); ++i, ++n)
		if (in[i] != fill) return false;
	if (fillCount) *fillCount = n;
	return true;
}

// ---- tests ----

static void headerTests() {
	std::printf("\nSCI_HDAT0/1 (9.6.9)\n");
	Format f; uint16_t kbps; uint32_t fs;
	vs10xx::decodeHeader(0x9044, 0xFFFB, &f, &kbps, &fs);
	check(f == Format::Mp3 && kbps == 128 && fs == 44100, "FFFB 9044: MP3, 128 kbit/s, 44.1 kHz");
	vs10xx::decodeHeader(0xE400, 0xFFFB, &f, &kbps, &fs);
	check(kbps == 320 && fs == 48000, "MPEG-1 layer III index 14: 320 kbit/s; samplerate 1: 48 kHz");
	vs10xx::decodeHeader(0x9000, 0xFFF3, &f, &kbps, &fs);
	check(f == Format::Mp3 && kbps == 80 && fs == 22050, "FFF3 (MPEG-2): index 9 is 80 kbit/s, 22.05 kHz");
	vs10xx::decodeHeader(0x0800, 0xFFE3, &f, &kbps, &fs);
	check(kbps == 0 && fs == 8000, "MPEG 2.5 (ID 0): bitrate index 0 has none, samplerate 2 is 8 kHz");
	vs10xx::decodeHeader(0xE000, 0xFFFD, &f, &kbps, &fs);
	check(f == Format::Mp2 && kbps == 384, "layer II, ID 3, index 14: 384");
	vs10xx::decodeHeader(0xE000, 0xFFFF, &f, &kbps, &fs);
	check(f == Format::Mp1 && kbps == 448, "layer I, ID 3, index 14: 448");
	vs10xx::decodeHeader(0x2000, 0xFFF7, &f, &kbps, &fs);
	check(f == Format::Mp1 && kbps == 48, "layer I, ID 2, index 2: 48");
	vs10xx::decodeHeader(16000, 0x4F67, &f, &kbps, &fs);
	check(f == Format::Ogg && kbps == 128, "Og: Ogg, HDAT0 16000 B/s is 128 kbit/s");
	vs10xx::decodeHeader(0, 0x7665, &f, &kbps, &fs);
	check(f == Format::Wav, "ve: WAV");
	vs10xx::decodeHeader(0, 0x4D54, &f, &kbps, &fs);
	check(f == Format::Midi, "MT: MIDI");
	vs10xx::decodeHeader(0, 0, &f, &kbps, &fs);
	check(f == Format::None, "0: nothing decoded");
	vs10xx::decodeHeader(0, 0x1234, &f, &kbps, &fs);
	check(f == Format::Unknown, "anything else: unknown");
	check(vs10xx::sineTestHz(126) == 5168, "sine test 126: 22050 x 30 / 128 = 5168 Hz (10.12.1's example)");
	check(vs10xx::sineTestHz(0x44) == 1000, "sine test 0x44: 32000 x 4 / 128 = 1000 Hz");
}

static void ringTests() {
	std::printf("\nAudioRing\n");
	audio::AudioRing<64> r;
	uint8_t in[100], out[100];
	for (int i = 0; i < 100; ++i) in[i] = (uint8_t)i;
	check(r.write(in, 100) == 64 && r.space() == 0, "takes what fits");
	check(r.read(out, 40) == 40 && out[39] == 39, "reads in order");
	check(r.write(in + 64, 36) == 36, "wraps");
	size_t n = r.read(out, 100);
	bool same = n == 60;
	for (size_t i = 0; i < n && same; ++i) same = out[i] == (uint8_t)(40 + i);
	check(same, "across the wrap, in order");
	check(!r.ended() && !r.failed(), "open: not ended");
	r.write(in, 3);
	r.finish();
	check(!r.ended(), "finished with bytes unread: not ended yet");
	r.read(out, 10);
	check(r.ended() && !r.failed(), "ended once read");
	r.reset();
	r.write(in, 5);
	r.fail();
	check(!r.failed(), "failed with bytes unread: those first");
	r.read(out, 10);
	check(r.failed() && r.ended(), "then failed");
}

template <typename TBus>
static void startupTest(const char* name, bool wired) {
	std::printf("\nstart-up, %s\n", name);
	Rig<TBus> rig(wired);
	check(rig.idle(), "reaches idle");
	check(rig.clean(), "no timing, overflow, speed or framing errors");
	check(wired ? (rig.chip.hardResets == 1 && rig.chip.softResets == 0)
	            : (rig.chip.hardResets == 0 && rig.chip.softResets == 1),
	      wired ? "XRESET used, no software reset" : "no XRESET: a software reset");
	check(rig.chip.reg[vs10xx::SCI_CLOCKF] == 0x8800, "CLOCKF 0x8800 (3.5x, +1.0x)");
	check(rig.chip.reg[vs10xx::SCI_VOL] == 0x2828, "VOL 0x2828 (-20 dB)");
	check(rig.chip.reg[vs10xx::SCI_MODE] == vs10xx::SM_SDINEW, "MODE: SM_SDINEW only");
	check(rig.chip.sciReads[vs10xx::SCI_STATUS] == 1 && rig.chip.sciReads[vs10xx::SCI_CLOCKF] == 1 &&
	      rig.chip.sciReads[vs10xx::SCI_VOL] == 1, "STATUS read, CLOCKF and VOL read back");
	check(rig.drv.info().paramVersion == 3, "extra parameters' version 3");
	check(rig.drv.stats().starts == 1 && rig.drv.lastFault() == Fault::None, "one start, no fault");
	check(rig.chip.clki() > 43e6 && rig.chip.clki() < 43.1e6, "CLKI 43 MHz after CLOCKF");
}

template <typename TBus>
static Rig<TBus>* playRig(bool wired = true) {
	auto* rig = new Rig<TBus>(wired);
	rig->idle();
	return rig;
}

template <typename TBus>
static void playTest(const char* name, uint8_t endFill) {
	std::printf("\nplaying an MP3 (128 kbit/s, 3 s), %s, endFillByte 0x%02X\n", name, endFill);
	Rig<TBus>* rig = playRig<TBus>();
	rig->chip.endFill = endFill;
	std::vector<uint8_t> file = makeMp3(9, 48000);
	audio::MemoryAudioSource src(file.data(), file.size());
	check(rig->drv.play(&src), "play() taken");
	check(!rig->drv.play(&src), "a second play() refused");
	bool sawInfo = false;
	uint16_t maxTime = 0;
	Result r = Result::None;
	rig->runUntil([&] {
		const vs10xx::Info& i = rig->drv.info();
		if (i.format == Format::Mp3 && i.kbps == 128 && i.sampleRate == 44100 && i.channels == 2) sawInfo = true;
		if (i.decodeTimeS > maxTime) maxTime = i.decodeTimeS;
		return rig->drv.takeResult(&r);
	}, 6000);
	check(r == Result::Ended, "ends: Ended");
	check(sawInfo, "info(): MP3, 128 kbit/s, 44100 Hz, stereo");
	check(maxTime >= 2, "decode time counted up");
	size_t fills = 0;
	check(fileThenFill(rig->chip.sdiIn, 0, file, endFill, &fills), "the chip got the file whole, then only endFillByte");
	check(fills >= 2052 + 32, "2052 fill bytes, SM_CANCEL, then 32 more at least");
	check(rig->chip.cancels == 1 && rig->chip.softResets == 0, "SM_CANCEL cleared: no software reset");
	check(rig->clean(), "no timing, overflow, speed or framing errors");
	check(rig->chip.sciWrites[vs10xx::SCI_DECODE_TIME] == 2, "DECODE_TIME written twice at the start (9.6.5)");
	check(rig->drv.stats().bytes == file.size() && rig->drv.stats().ended == 1, "stats: every byte, one ended");
	check(rig->drv.endFillByte() == endFill, "endFillByte read from X:0x1E06");
	check(rig->drv.ready() && rig->drv.info().format == Format::None, "idle again, info cleared");

	std::vector<uint8_t> ogg = makeOgg(20000);
	audio::MemoryAudioSource s2(ogg.data(), ogg.size());
	const size_t from = rig->chip.sdiIn.size();
	rig->drv.play(&s2);
	bool sawOgg = false;
	r = Result::None;
	rig->runUntil([&] {
		if (rig->drv.info().format == Format::Ogg && rig->drv.info().kbps == 128) sawOgg = true;
		return rig->drv.takeResult(&r);
	}, 6000);
	check(r == Result::Ended && sawOgg, "then an Ogg file: Ended, info() Ogg 128 kbit/s");
	check(fileThenFill(rig->chip.sdiIn, from, ogg, endFill, nullptr), "the second file whole, then fill");
	check(rig->clean() && rig->chip.cancels == 2, "still clean, two cancels");
	delete rig;
}

static void stopTest() {
	std::printf("\nstop() in the middle\n");
	Rig<VsBus> rig;
	rig.idle();
	std::vector<uint8_t> file = makeMp3(9, 64000);
	audio::MemoryAudioSource src(file.data(), file.size());
	check(!rig.drv.stop(), "stop() with nothing playing: refused");
	rig.drv.play(&src);
	rig.runUntil([&] { return rig.chip.nowNs > 1000000000ull; }, 2000);
	check(rig.drv.playing(), "playing after 1 s");
	check(rig.drv.stop(), "stop() taken");
	const Result r = rig.waitResult(3000);
	check(r == Result::Stopped, "Stopped");
	check(rig.chip.cancels == 1 && rig.chip.softResets == 0, "cancelled without a software reset");
	const size_t end = rig.chip.fileEnds.empty() ? 0 : rig.chip.fileEnds[0];
	check(end > 0 && end < file.size(), "cancelled part way through");
	check(memcmp(rig.chip.sdiIn.data(), file.data(), end) == 0, "the file up to the cancel, in order");
	size_t tail = 0;
	bool allFill = true;
	for (size_t i = end; i < rig.chip.sdiIn.size(); ++i, ++tail) allFill = allFill && rig.chip.sdiIn[i] == 0;
	check(allFill && tail >= 2052, "then 2052 endFillBytes (10.5.2 step 5)");
	check(rig.clean(), "clean");
	check(rig.drv.stats().stopped == 1, "stats: one stopped");
}

static void cancelNeverTests() {
	std::printf("\nSM_CANCEL never clears\n");
	{
		Rig<VsBus> rig;
		rig.idle();
		rig.chip.cancelNever = true;
		std::vector<uint8_t> file = makeMp3(9, 8000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		check(rig.waitResult(5000) == Result::Ended, "at the end of a file: still Ended");
		check(rig.chip.softResets == 1 && rig.drv.stats().softResets == 1, "after a software reset (10.5.1 step 6)");
		check(rig.chip.reg[vs10xx::SCI_CLOCKF] == 0x8800 && rig.chip.reg[vs10xx::SCI_VOL] == 0x2828,
		      "CLOCKF and VOL written again after it");
		check(rig.clean(), "clean");
		rig.chip.cancelNever = false;
		audio::MemoryAudioSource again(file.data(), file.size());
		rig.drv.play(&again);
		check(rig.waitResult(5000) == Result::Ended, "the next file plays");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		rig.chip.cancelNever = true;
		std::vector<uint8_t> file = makeMp3(9, 64000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		rig.runUntil([&] { return rig.chip.nowNs > 500000000ull; }, 1000);
		rig.drv.stop();
		check(rig.waitResult(5000) == Result::Stopped, "stop(): Stopped");
		check(rig.chip.softResets == 1, "after a software reset (10.5.2 step 3)");
		check(rig.clean(), "clean");
	}
}

// A source that says failed() without ever saying ended().
class BrokenSource : public audio::iAudioSource {
public:
	explicit BrokenSource(const std::vector<uint8_t>& f) : file(f) {}
	size_t read(uint8_t* buf, size_t max) override {
		if (broken) return 0;
		size_t n = file.size() - pos;
		if (n > max) n = max;
		memcpy(buf, file.data() + pos, n);
		pos += n;
		if (pos >= file.size() / 2) broken = true;
		return n;
	}
	bool ended() const override { return false; }
	bool failed() const override { return broken; }
	const std::vector<uint8_t>& file;
	size_t pos = 0;
	bool broken = false;
};

static void sourceTests() {
	std::printf("\nslow and failing sources\n");
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(14, 30000);   // 320 kbit/s
		audio::AudioRing<1024> ring;
		size_t fed = 0;
		rig.drv.play(&ring);
		Result r = Result::None;
		uint64_t lastFeed = 0;
		rig.runUntil([&] {
			// A reader that gives 512 bytes every 10 ms: 51 KB/s against 40 KB/s
			// of audio, in bursts, so the player sometimes waits.
			if (fed < file.size() && rig.chip.nowNs - lastFeed >= 10000000ull) {
				lastFeed = rig.chip.nowNs;
				size_t n = file.size() - fed;
				if (n > 512) n = 512;
				fed += ring.write(file.data() + fed, n);
				if (fed == file.size()) ring.finish();
			}
			return rig.drv.takeResult(&r);
		}, 5000);
		check(r == Result::Ended, "a reader in bursts: Ended");
		check(rig.drv.stats().starved > 0, "the player waited for it (starved counted)");
		check(fileThenFill(rig.chip.sdiIn, 0, file, 0, nullptr), "every byte, in order");
		check(rig.clean(), "clean");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(9, 4000);
		audio::AudioRing<8192> ring;
		ring.write(file.data(), file.size());
		ring.fail();
		rig.drv.play(&ring);
		check(rig.waitResult(3000) == Result::SourceFailed, "a source that fails: SourceFailed");
		check(fileThenFill(rig.chip.sdiIn, 0, file, 0, nullptr) && rig.chip.cancels == 1,
		      "what it gave, then the end of a file");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(9, 4000);
		BrokenSource src(file);
		rig.drv.play(&src);
		check(rig.waitResult(3000) == Result::SourceFailed, "failed() without ended(): SourceFailed");
	}
}

static void faultTests() {
	std::printf("\nfaults\n");
	{
		Rig<VsBus> rig;
		rig.chip.absent = true;
		rig.runUntil([&] { return rig.drv.stats().faults > 0; }, 500);
		check(rig.drv.lastFault() == Fault::NoBoot, "no chip, DREQ low: NoBoot");
	}
	{
		Rig<VsBus> rig;
		rig.chip.absent = true;
		rig.chip.absentDreq = true;
		rig.runUntil([&] { return rig.drv.stats().faults > 0; }, 500);
		check(rig.drv.lastFault() == Fault::NoChip, "no chip, DREQ high, SO reads 0xFF: NoChip");
		rig.chip.absentRead = 0x00;
		rig.runUntil([&] { return rig.drv.stats().faults > 1; }, 3000);
		check(rig.drv.lastFault() == Fault::NoChip, "SO reads 0x00: NoChip");
		rig.chip.absent = false;
		check(rig.runUntil([&] { return rig.drv.ready(); }, 3000), "the chip appears: started after the back-off");
		check(rig.drv.lastFault() == Fault::None && rig.chip.hardResets >= 2, "fault cleared, reset again");
	}
	{
		Rig<VsBus> rig;
		rig.chip.statusValue = 0x0030;   // SS_VER 3: a VS1003
		rig.runUntil([&] { return rig.drv.stats().faults > 0; }, 500);
		check(rig.drv.lastFault() == Fault::WrongChip, "SS_VER 3: WrongChip");
	}
	{
		Rig<VsBus> rig;
		rig.chip.clockfIgnored = true;
		rig.runUntil([&] { return rig.drv.stats().faults > 0; }, 500);
		check(rig.drv.lastFault() == Fault::ConfigMismatch, "CLOCKF doesn't take: ConfigMismatch");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		rig.chip.stall = true;
		std::vector<uint8_t> file = makeMp3(9, 20000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		check(rig.waitResult(4000) == Result::Fault, "a decoder that stops taking data: Fault");
		check(rig.drv.lastFault() == Fault::DreqStuck, "DreqStuck, after param.dreqTimeoutMs");
		check(rig.chip.overflows == 0, "nothing sent past DREQ's 32 bytes");
		rig.chip.stall = false;
		check(rig.runUntil([&] { return rig.drv.ready(); }, 3000) && rig.chip.hardResets == 2, "started again by XRESET");
		audio::MemoryAudioSource s2(file.data(), file.size());
		rig.drv.play(&s2);
		check(rig.waitResult(4000) == Result::Ended, "and plays the next file");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		rig.chip.dreqStuckLow = true;
		std::vector<uint8_t> file = makeMp3(9, 20000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		check(rig.waitResult(4000) == Result::Fault && rig.drv.lastFault() == Fault::DreqStuck, "DREQ stuck low: Fault");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(9, 20000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.sdi.refuseNext = 5;
		rig.sci.refuseNext = 3;
		rig.drv.play(&src);
		check(rig.waitResult(4000) == Result::Ended, "a few transfers refused (bus in use): plays on");
		check(fileThenFill(rig.chip.sdiIn, 0, file, 0, nullptr), "nothing lost or repeated");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(9, 20000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		rig.runUntil([&] { return rig.chip.nowNs > 300000000ull; }, 500);
		rig.sdi.failAll = true;
		check(rig.waitResult(1000) == Result::Fault && rig.drv.lastFault() == Fault::Bus, "SDI transfers failing: Fault, Bus");
		rig.sdi.failAll = false;
		check(rig.runUntil([&] { return rig.drv.ready(); }, 3000), "started again");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		std::vector<uint8_t> file = makeMp3(9, 20000);
		audio::MemoryAudioSource src(file.data(), file.size());
		rig.drv.play(&src);
		rig.runUntil([&] { return rig.chip.nowNs > 300000000ull; }, 500);
		rig.sdi.hang = true;
		check(rig.waitResult(1000) == Result::Fault, "an SDI transfer that never lands: Fault");
		rig.sdi.hang = false;
		check(rig.runUntil([&] { return rig.drv.ready(); }, 3000), "started again once it lands");
	}
	{
		Rig<VsBus> rig;
		rig.idle();
		rig.sci.refuse = true;
		rig.drv.setVolume(10, 10);
		rig.runUntil([&] { return rig.drv.stats().faults > 0; }, 500);
		check(rig.drv.lastFault() == Fault::Bus, "SCI refused for longer than the bus timeout: Fault, Bus");
	}
}

static void volumeTests() {
	std::printf("\nvolume and bass\n");
	Rig<VsBus> rig;
	rig.idle();
	check(!rig.drv.setVolume(255, 0), "255 (the analog power-down) refused");
	check(rig.drv.setVolume(0, 20), "setVolume(0, 20)");
	rig.runUntil([&] { return rig.chip.reg[vs10xx::SCI_VOL] == 0x0014; }, 200);
	check(rig.chip.reg[vs10xx::SCI_VOL] == 0x0014, "idle: VOL 0x0014");
	std::vector<uint8_t> file = makeMp3(9, 32000);
	audio::MemoryAudioSource src(file.data(), file.size());
	rig.drv.play(&src);
	rig.runUntil([&] { return rig.chip.nowNs > 500000000ull; }, 1000);
	rig.drv.setVolume(60, 60);
	rig.drv.setBass(0x00F6);
	rig.runUntil([&] { return rig.chip.reg[vs10xx::SCI_BASS] == 0x00F6; }, 200);
	check(rig.chip.reg[vs10xx::SCI_VOL] == 0x3C3C && rig.chip.reg[vs10xx::SCI_BASS] == 0x00F6, "while playing: VOL 0x3C3C, BASS 0x00F6");
	const Result r = rig.waitResult(4000);
	size_t fills = 0;
	const bool whole = fileThenFill(rig.chip.sdiIn, 0, file, 0, &fills);
	if (!whole) std::printf("    result %d, sdiIn %zu, file %zu\n", (int)r, rig.chip.sdiIn.size(), file.size());
	check(r == Result::Ended && whole, "the file still whole");
	check(rig.clean(), "clean");
}

static void sineTests() {
	std::printf("\nthe sine test (10.12.1)\n");
	Rig<VsBus> rig;
	rig.idle();
	const uint32_t resets = rig.chip.hardResets;
	check(rig.drv.sineTest(126), "sineTest(126) taken");
	rig.runUntil([&] { return rig.drv.testing() && rig.chip.sineOn; }, 500);
	check(rig.chip.sineOn && rig.chip.sineN == 126 && rig.chip.sineStarts == 1, "the chip plays sine 126 (5168 Hz)");
	check(rig.chip.hardResets == resets + 1, "after a reset (10.12)");
	check(rig.chip.reg[vs10xx::SCI_MODE] & vs10xx::SM_TESTS, "SM_TESTS set");
	check(!rig.drv.play(nullptr) && !rig.drv.ready(), "not ready while testing");
	rig.drv.setVolume(10, 254);
	rig.runUntil([&] { return rig.chip.reg[vs10xx::SCI_VOL] == 0x0AFE; }, 300);
	check(rig.chip.reg[vs10xx::SCI_VOL] == 0x0AFE, "volume during the test (one channel only)");
	check(rig.drv.endTest(), "endTest() taken");
	check(rig.idle(), "idle again");
	check(!rig.chip.sineOn && rig.chip.testExits == 1, "the exit sequence sent");
	check(!(rig.chip.reg[vs10xx::SCI_MODE] & vs10xx::SM_TESTS), "SM_TESTS cleared");
	check(rig.clean(), "clean");
	std::vector<uint8_t> file = makeMp3(9, 8000);
	audio::MemoryAudioSource src(file.data(), file.size());
	const size_t from = rig.chip.sdiIn.size();
	rig.drv.play(&src);
	check(rig.waitResult(3000) == Result::Ended && fileThenFill(rig.chip.sdiIn, from, file, 0, nullptr), "then plays a file");
}

// A thread round its loop in 200 ns, so DREQ is looked at well inside the
// 16..40 CLKI the chip takes to pull it low after an SCI operation.
static void fastLoopTest() {
	std::printf("\na driver loop of 200 ns (DREQ read before the chip has lowered it)\n");
	Rig<VsBus> rig;
	rig.loopNs = 200;
	check(rig.idle(), "starts");
	std::vector<uint8_t> file = makeMp3(9, 16000);
	audio::MemoryAudioSource src(file.data(), file.size());
	rig.drv.play(&src);
	rig.runUntil([&] { return rig.chip.nowNs > 300000000ull; }, 1000);
	rig.drv.setVolume(3, 3);
	check(rig.waitResult(4000) == Result::Ended, "plays");
	rig.drv.sineTest(0x44);
	rig.runUntil([&] { return rig.chip.sineOn; }, 500);
	rig.drv.endTest();
	check(rig.idle(), "the sine test, the slow CLOCKF and MODE writes");
	check(rig.chip.early == 0, "no operation finished early");
	check(rig.clean(), "clean");
}

static void resetGlitchTest() {
	std::printf("\nDREQ high in reset and just after it (a made-up chip)\n");
	Rig<VsBus> rig;
	rig.chip.dreqGlitch = true;
	check(rig.idle(), "starts");
	check(rig.chip.beforeBoot == 0 && rig.clean(), "no SCI operation before the chip had booted");
}

static void wrapTest() {
	std::printf("\na ms counter about to wrap\n");
	Rig<VsBus> rig;
	rig.msOffset = 0xFFFFFFFFu - 1500u;
	check(rig.idle(), "starts");
	std::vector<uint8_t> file = makeMp3(9, 48000);
	audio::MemoryAudioSource src(file.data(), file.size());
	rig.drv.play(&src);
	bool sawInfo = false;
	Result r = Result::None;
	rig.runUntil([&] { if (rig.drv.info().format == Format::Mp3) sawInfo = true; return rig.drv.takeResult(&r); }, 6000);
	check(r == Result::Ended && sawInfo, "plays across the wrap, info read on time");
	check(rig.clean(), "clean");
}

static void speedTest() {
	std::printf("\nthe simulator's SPI speed check\n");
	Rig<VsBus> rig;
	rig.chip.spiHz = 2.0e6;   // over CLKI/7 at 1.0x: SCI reads too fast
	rig.idle();
	check(rig.chip.tooFast > 0, "2 MHz before CLOCKF: flagged (the driver needs 1.75 MHz or less)");
}

class XProbe : public xvs1053 {
public:
	using xvs1053::xvs1053;
	void callSleep(uint32_t ms) { sleep(ms); }
};

static void rtosTest() {
	std::printf("\nxvs1053 (CMSIS-RTOS2 stand-in)\n");
	Vs1053 chip;
	Vs1053Pins pins(chip);
	VsBus sci(chip, false), sdi(chip, true);
	XProbe drv(vs1053_default_param(&pins), sci, sdi);
	int me = 0;
	g_rtos.current = &me;
	for (int i = 0; i < 200 && !drv.ready(); ++i) { chip.advanceUs(1000); drv.main((uint32_t)(chip.nowNs / 1000000u)); }
	check(drv.ready(), "starts");
	const int blocks = g_rtos.blocks;
	drv.main((uint32_t)(chip.nowNs / 1000000u));
	check(g_rtos.blocks == blocks + 1 && g_rtos.lastTimeout == vs1053::kIdleSleepMs, "idle: sleeps 100 ticks");
	g_rtos.tickFreq = 32768;
	drv.main((uint32_t)(chip.nowNs / 1000000u));
	check(g_rtos.lastTimeout == 3277, "100 ms at 32768 Hz: 3277 ticks");
	g_rtos.tickFreq = 1000;
	const int sets = g_rtos.sets;
	drv.setVolume(1, 1);
	check(g_rtos.sets == sets + 1, "a request wakes the thread");
	const int b2 = g_rtos.blocks;
	g_rtos.flags[&me] = 0;
	drv.main((uint32_t)(chip.nowNs / 1000000u));
	check(g_rtos.blocks == b2, "with work pending it doesn't sleep");
	drv.onDreqFromIsr();
	check(g_rtos.sets == sets + 2, "DREQ's interrupt wakes it");
	for (int i = 0; i < 50 && !drv.ready(); ++i) { chip.advanceUs(1000); drv.main((uint32_t)(chip.nowNs / 1000000u)); }
	std::vector<uint8_t> file = makeMp3(9, 4000);
	audio::MemoryAudioSource src(file.data(), file.size());
	check(drv.play(&src), "play()");
	const int b3 = g_rtos.blocks;
	g_rtos.flags[&me] = 0;
	drv.callSleep(100);
	check(g_rtos.blocks == b3, "a play() waiting: sleep() returns at once");
}

int main() {
	headerTests();
	ringTests();
	startupTest<VsBus>("bare transports, XRESET wired", true);
	startupTest<VsBus>("bare transports, no XRESET", false);
	startupTest<VsSpi>("two SpiBlockTransports on one bus", true);
	playTest<VsBus>("bare transports", 0x00);
	playTest<VsSpi>("SpiBlockTransports", 0x5A);
	stopTest();
	cancelNeverTests();
	sourceTests();
	faultTests();
	volumeTests();
	sineTests();
	fastLoopTest();
	resetGlitchTest();
	wrapTest();
	speedTest();
	rtosTest();
	std::printf("\n%s\n", g_failures ? "FAILED" : "all passed");
	return g_failures ? 1 : 0;
}
