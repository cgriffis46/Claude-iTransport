/*
 * vl53l8cx_test.cpp
 *
 * Host test for vl53l8cx<TTransport, N>. No hardware, HAL or RTOS needed.
 * IT is the itransport folder (iTransport/itransport):
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc -I. -Istub -I$IT/inc -I<isensor>/inc \
 *       vl53l8cx_test.cpp ../src/vl53l8cx_buffers.c $IT/src/BusTransport.cpp \
 *       $IT/src/SpiBlockTransport.cpp -o vl53l8cx_test
 *   (compile vl53l8cx_buffers.c with gcc, as C, and link it)
 *
 * The chip is test/SimVl53l8cx.h; vl53l8cx_ref_test.cpp runs ST's own ULD
 * on the same simulated chip and compares what each leaves in it.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xvl53l8cx.h"	// pulls in vl53l8cx.h. stub/cmsis_os2.h stands in for the RTOS
#include "Vl53l8cxLoop.h"

using namespace VL53;

SimOs g_os;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

// Runs main() three times a ms (each call issues or lands at most one
// transfer; at a few MHz most take well under a ms). Returns frames seen.
template <typename TSensor>
int run(TSensor& s, SimVl53l8cx& chip, uint32_t start, uint32_t ms, uint32_t* firstAt = nullptr) {
	int frames = 0;
	for (uint32_t i = 0; i < ms; ++i) {
		chip.now = start + i;
		chip.tick();
		for (int k = 0; k < 3; ++k) s.main(chip.now);
		if (s.newData()) {
			if (firstAt && frames == 0) *firstAt = chip.now;
			++frames;
		}
	}
	return frames;
}

static vl53l8cx_param_t params(uint8_t res = 64, uint8_t hz = 10) {
	vl53l8cx_param_t p = {};
	p.resolution = res;
	p.frequency_hz = hz;
	p.mode = vl53l8cx_continuous;
	p.sharpener_percent = 0xFF;
	p.target_order = vl53l8cx_order_keep;
	return p;
}

static std::vector<uint8_t> host(const SimVl53l8cx& c, uint16_t idx) { return c.dciHost(idx); }

template <typename TTransport>
void normalRun(const char* name) {
	std::printf("%s\n", name);
	SimVl53l8cx chip;
	vl53l8cx<TTransport, 1> tof(params(), chip);
	check(tof.zones() == 0 && std::isnan(tof.getRange()), "nothing before the first frame");
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 3000, &firstAt);
	std::printf("        %d frames in 3 s, the first at %u ms; %u byte frames\n", n, (unsigned)firstAt, (unsigned)tof.frameBytes());
	check(tof.ranging() && chip.isRanging() && chip.mcuBoots == 1, "booted once, ranging");
	check(chip.firmwareBytes == 86016, "the 86016 byte firmware written once");
	check(chip.offsets.size() == 2 && chip.xtalks.size() == 2 && chip.configs.size() == 1,
		"offset and crosstalk for 4x4 (init), then for 8x8; the configuration once");
	if (chip.configs.empty() || !tof.ranging()) { check(false, "start-up didn't finish: the rest skipped"); return; }
	check(chip.configs[0][107] == 2 && chip.configs[0][106] == VL53L8CX_DEFAULT_CONFIGURATION[106]
		&& std::equal(chip.configs[0].begin() + 108, chip.configs[0].end(), VL53L8CX_DEFAULT_CONFIGURATION + 108),
		"ST's default configuration, byte 107 = 2 for one target");
	check(chip.refused == 0 && chip.commandsWhileRanging == 0, "every command understood; none while ranging");
	const std::vector<uint8_t> zc = host(chip, 0x5450), fq = host(chip, 0x5458), rm = host(chip, 0xAD30), dss = host(chip, 0xAD38);
	check(zc[0] == 8 && zc[1] == 8 && zc[4] == 4 && zc[5] == 4 && zc[2] == 0x21 && zc[7] == 0xA5, "zone configuration 8x8, its other bytes kept");
	check(dss[4] == 16 && dss[6] == 16 && dss[9] == 1 && dss[0] == 1 && dss[15] == 16, "DSS for 8x8, its other bytes kept");
	check(fq[1] == 10 && fq[0] == 0x10, "10 Hz");
	check(rm[1] == 1 && rm[3] == 3 && host(chip, 0xD964)[0] == 0, "continuous, single range 0");
	const std::vector<uint8_t> pipe = host(chip, 0xDB80), cfg = host(chip, 0xD968), en = host(chip, 0xD970);
	check(pipe.size() == 4 && pipe[0] == 1 && pipe[2] == 1, "pipe control: one target");
	check((uint32_t)(cfg[0] | (cfg[1] << 8)) == tof.frameBytes() && cfg[4] == 13 && tof.frameBytes() == vl53l8cx_frame_bytes(64, 1),
		"output configuration: the frame size (8x8, one target) and 13 blocks");
	check(en[0] == 0xFF && en[1] == 0x07 && en[15] == 0xC0, "every output but the motion indicator");
	check(n >= (int)(3000 - firstAt) / 100 && n <= (int)(3000 - firstAt) / 100 + 1 && firstAt < 600, "a frame every 100 ms, the first within 600 ms");
	const auto& r = tof.results();
	check(r.zones == 64 && r.distance_mm[0] == 750 && r.distance_mm[63] == 750 && r.target_status[0] == 5,
		"64 zones, 750 mm, status 5");
	check(r.range_sigma_mm[5] == 3 && r.signal_per_spad[5] == 400 && r.reflectance[5] == 20 && r.ambient_per_spad[5] == 3
		&& r.nb_spads_enabled[5] == 0x1200 && r.silicon_temp_c == 31, "ST's scaling: sigma /128, signal /2048, reflectance /2, ambient /2048");
	check(std::fabs(tof.getRange() - 0.75f) < 1e-6f, "Rangefinder: 0.75 m");
	check(tof.corruptFrames() == 0 && tof.late() == 0, "no corrupt or late frames");
}

static void targets() {
	std::printf("four targets per zone, 4x4, 30 Hz\n");
	SimVl53l8cx chip;
	for (int z = 0; z < 16; ++z) {
		chip.nbTarget[z] = 2;
		chip.rawDistance[4 * z] = 4 * 600; chip.rawDistance[4 * z + 1] = 4 * 1450;	// the belt, and a reflection behind it
		chip.status[4 * z] = 5; chip.status[4 * z + 1] = 9; chip.status[4 * z + 2] = 0; chip.status[4 * z + 3] = 0;
	}
	chip.nbTarget[3] = 0;	// nothing in zone 3
	vl53l8cx<LoopSpi, 4> tof(params(16, 30), chip);
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 2000, &firstAt);
	std::printf("        %d frames, the first at %u ms\n", n, (unsigned)firstAt);
	const auto& r = tof.results();
	if (chip.configs.empty() || !tof.ranging()) { check(false, "start-up didn't finish"); return; }
	check(chip.configs.size() == 1 && chip.configs[0][107] == 4, "configuration byte 107 = 4");
	check(host(chip, 0x5478)[0x0C] == 4 && host(chip, 0x5478)[0] == 1 && host(chip, 0xDB80)[0] == 4, "firmware target count 4 (its other bytes kept), pipe 4");
	check(tof.frameBytes() == vl53l8cx_frame_bytes(16, 4), "frame size for 4x4, four targets");
	check(n >= (int)(2000 - firstAt) / 34, "a frame every 33 ms");
	check(r.zones == 16 && r.distance_mm[0] == 600 && r.distance_mm[1] == 1450 && r.target_status[1] == 9,
		"two targets in zone 0: 600 mm and 1450 mm");
	check(r.target_status[12] == 255 && r.target_status[15] == 255 && r.target_status[16] == 5, "zone 3 has none: status 255 for all four");
	check(std::fabs(tof.getRange() - 0.6f) < 1e-6f, "the nearest valid target");
	check(host(chip, 0x5450)[0] == 4, "4x4");
}

static void options() {
	std::printf("autonomous, integration time, sharpener, target order\n");
	SimVl53l8cx chip;
	vl53l8cx_param_t p = params(16, 5);
	p.mode = vl53l8cx_autonomous; p.integration_ms = 20; p.sharpener_percent = 20; p.target_order = vl53l8cx_order_closest;
	vl53l8cx<BlockBus, 1> tof(p, chip);
	run(tof, chip, 0, 1500);
	const std::vector<uint8_t> it = host(chip, 0x545C), rm = host(chip, 0xAD30);
	check(rm[1] == 3 && rm[3] == 2 && rm[0] == 0x44 && host(chip, 0xD964)[0] == 1, "autonomous, single range 1, other bytes kept");
	check((uint32_t)(it[0] | (it[1] << 8) | (it[2] << 16)) == 20000 && it[4] == 1 && it[19] == 16, "integration 20000 us, the rest kept");
	check(host(chip, 0xAED8)[0x0D] == 51 && host(chip, 0xAE64)[0] == 1, "sharpener 20 % (51), closest first");
	check(tof.ranging(), "ranging");
	SimVl53l8cx c2; vl53l8cx_param_t q = params(64, 40); q.integration_ms = 5000; q.sharpener_percent = 150;
	vl53l8cx<BlockBus, 1> t2(q, c2);
	run(t2, c2, 0, 1500);
	check(host(c2, 0x5458)[1] == 15 && host(c2, 0x545C)[0] == 0x88 && host(c2, 0xAED8)[0x0D] == 252, "8x8 held to 15 Hz; integration left alone in continuous mode; sharpener held to 99 %");
}

static void faults() {
	std::printf("faults\n");
	{
		SimVl53l8cx chip; chip.present = false;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		check(run(tof, chip, 0, 3000) == 0 && !tof.ranging(), "absent: no frames");
		chip.present = true;
		check(run(tof, chip, 3000, 4000) > 0, "plugged in: ranging");
	}
	{
		SimVl53l8cx chip; chip.neverBoots = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		run(tof, chip, 0, 2000);
		check(!tof.ranging() && chip.firmwareBytes == 0, "never boots: 2 s, then again; no firmware sent");
	}
	{
		SimVl53l8cx chip; chip.noFwAccess = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		run(tof, chip, 0, 2500);
		check(!tof.ranging() && chip.firmwareBytes == 0, "no firmware access: fails before the download");
	}
	{
		SimVl53l8cx chip; chip.corruptFirmware = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		run(tof, chip, 0, 1500);
		check(!tof.ranging() && chip.mcuBoots == 0 && chip.firmwareBytes >= 86016, "a corrupted firmware doesn't boot: fails");
	}
	{
		SimVl53l8cx chip; chip.commandsHang = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		run(tof, chip, 0, 2500);
		check(!tof.ranging() && chip.offsets.empty(), "the NVM command never answered: fails after 2 s");
	}
	{
		SimVl53l8cx chip; chip.laserFault = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		check(run(tof, chip, 0, 1500) == 0 && !tof.ranging() && chip.starts >= 1 && tof.lastError() == 1, "laser safety fault: refused");
	}
	{
		SimVl53l8cx chip; chip.wrongSize = true;
		vl53l8cx<BlockBus, 1> tof(params(), chip);
		check(run(tof, chip, 0, 1500) == 0 && chip.starts >= 1, "the firmware's frame size differs: refused");
	}
	{
		SimVl53l8cx chip;
		SimPins pins(chip);
		vl53l8cx_param_t p = params(); p.pins = &pins;
		vl53l8cx<LoopSpi, 1> tof(p, chip);
		run(tof, chip, 0, 1500);
		chip.framesStop = true;
		const int before = chip.mcuBoots;
		run(tof, chip, 1500, 900);
		check(!tof.ranging() || chip.mcuBoots > before, "frames stop: two periods + 500 ms, then a fault");
		chip.framesStop = false;
		run(tof, chip, 2400, 2500);
		check(tof.ranging() && pins.cycles >= 2 && chip.mcuBoots == before + 1, "LPn cycled, booted again, ranging");
	}
	{
		SimVl53l8cx chip;
		vl53l8cx<LoopSpi, 1> tof(params(), chip);
		run(tof, chip, 0, 1500);
		chip.go2Error = true;
		run(tof, chip, 1500, 300);
		check(!tof.ranging() && tof.lastError() == 0x42, "a GO2 error in the frame status: a fault (0x42 kept)");
	}
	{
		SimVl53l8cx chip;
		vl53l8cx<LoopSpi, 1> tof(params(), chip);
		run(tof, chip, 0, 1500);
		chip.corruptNextFrame = true;
		const int n = run(tof, chip, 1500, 500);
		check(tof.corruptFrames() == 1 && n == 4 && tof.ranging(), "a frame whose IDs differ: dropped, counted, carries on");
	}
}

static void reconfigureRun() {
	std::printf("reconfigure() while ranging: 8x8 10 Hz -> 4x4 30 Hz\n");
	SimVl53l8cx chip;
	vl53l8cx<LoopSpi, 1> tof(params(), chip);
	run(tof, chip, 0, 1500);
	const size_t offsets = chip.offsets.size();
	tof.reconfigure(params(16, 30));
	const int n = run(tof, chip, 1500, 1000);
	std::printf("        %d frames in the second after\n", n);
	check(chip.stops == 1 && chip.mcuBoots == 1 && chip.starts == 2, "ST's stop, no reboot, started again");
	check(chip.offsets.size() == offsets + 1 && host(chip, 0x5450)[0] == 4 && host(chip, 0x5458)[1] == 30, "offset for 4x4, 30 Hz");
	check(n >= 20 && tof.zones() == 16 && tof.frameBytes() == vl53l8cx_frame_bytes(16, 1), "frames every 33 ms, 16 zones");
	check(chip.commandsWhileRanging == 0, "no command while ranging");
}

static void interrupts() {
	std::printf("INT\n");
	SimVl53l8cx chip;
	vl53l8cx_param_t p = params(); p.use_interrupt = true;
	vl53l8cx<LoopSpi, 1> tof(p, chip);
	chip.onInterrupt = [&tof]() { tof.onInt(); };
	int n = 0; int readyAtFirst = 0, ready = 0;
	for (uint32_t t = 0; t < 3000; ++t) {
		chip.now = t; chip.tick();
		for (int k = 0; k < 3; ++k) {
			const vl53l8cx_state_t before = tof.state();
			tof.main(t);
			if (before == vl53l8cx_ready_state && tof.state() == vl53l8cx_wait_ready_state) ++ready;
		}
		if (tof.newData()) { if (n == 0) readyAtFirst = ready; ++n; }
	}
	std::printf("        %d frames, %d status reads after the first\n", n, ready - readyAtFirst);
	check(n >= 25 && ready - readyAtFirst == n - 1, "one status read per frame");
}

static void rollover() {
	std::printf("tick rollover\n");
	SimVl53l8cx chip; chip.now = 0xFFFFFC00u; chip.powerOn();
	vl53l8cx<LoopSpi, 1> tof(params(), chip);
	check(run(tof, chip, 0xFFFFFC00u, 3000) >= 24, "frames across the 32-bit ms wrap");
}

static void rtos() {
	std::printf("xvl53l8cx (CMSIS-RTOS2)\n");
	SimVl53l8cx chip;
	vl53l8cx_param_t p = params(); p.use_interrupt = true;
	xvl53l8cx<LoopSpi, 1> tof(p, chip);
	run(tof, chip, 0, 1500);
	uint32_t longest = 0; for (uint32_t w : g_os.waits) if (w > longest) longest = w;
	check(!g_os.waits.empty() && longest <= 100, "sleeps on its thread flag, never more than 100 ms");
	tof.onInt();
	check((g_os.flags & 0x00100000u) != 0, "onInt() sets the thread's flag (0x00100000)");
	g_os.flags = 0;
}

static void transfers() {
	std::printf("transfers\n");
	SimVl53l8cx chip;
	vl53l8cx<BlockBus, 4> tof(params(), chip);
	run(tof, chip, 0, 1500);
	check(sizeof(tof) < 9000, "the driver's RAM (four targets)");
	std::printf("        sizeof: N=1 %zu, N=4 %zu bytes (with the transport)\n", sizeof(vl53l8cx<BlockBus, 1>), sizeof(vl53l8cx<BlockBus, 4>));
}

int main() {
	normalRun<BlockBus>("8x8, one target, on vl53l8cx<BlockBus>: a bare iBlockTransport");
	normalRun<LoopSpi>("the same on itransport's SpiBlockTransport");
	targets();
	options();
	faults();
	reconfigureRun();
	interrupts();
	rollover();
	rtos();
	transfers();
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
