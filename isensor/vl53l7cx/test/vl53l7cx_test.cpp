/*
 * vl53l7cx_test.cpp
 *
 * Host test for vl53l7cx<TTransport, N> on itransport's real
 * I2cBlockTransport. No hardware, HAL or RTOS needed. IT is the itransport
 * folder (iTransport/itransport), L8 isensor/vl53l8cx:
 *
 *   g++ -std=c++14 -Wall -Wextra -I../inc -I. -Istub -I$L8/inc -I$L8/test -I$IT/inc \
 *       -I<isensor>/inc vl53l7cx_test.cpp ../src/vl53l7cx_buffers.c $L8/src/vl53l8cx_buffers.c \
 *       $IT/src/BusTransport.cpp $IT/src/I2cBlockTransport.cpp -o vl53l7cx_test
 *   (compile the two buffers files with gcc, as C, and link them)
 *
 * The chip is isensor/vl53l8cx/test/SimVl53l8cx.h made a VL53L7CX
 * (asL7()); vl53l7cx_ref_test.cpp runs ST's own ULD on the same simulated
 * chip and compares what each leaves in it.
 */

#include <cstdio>
#include <cmath>
#include <vector>
#include "xvl53l7cx.h"	// pulls in vl53l7cx.h. stub/cmsis_os2.h stands in for the RTOS
#include "Vl53l7cxLoop.h"

using namespace VL53;

SimOs g_os;

static int g_failures = 0;
static void check(bool ok, const char* what) {
	std::printf("  %s  %s\n", ok ? "ok  " : "FAIL", what);
	if (!ok) ++g_failures;
}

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

static vl53l7cx_param_t params(uint8_t res = 64, uint8_t hz = 10) {
	vl53l7cx_param_t p = {};
	p.resolution = res;
	p.frequency_hz = hz;
	p.mode = vl53l8cx_continuous;
	p.sharpener_percent = 0xFF;
	p.target_order = vl53l8cx_order_keep;
	return p;
}

// A DCI value in host order, padded with zeros (a value never written reads as 0s, not past the end).
static std::vector<uint8_t> host(const SimVl53l8cx& c, uint16_t idx) {
	std::vector<uint8_t> v = c.dciHost(idx);
	if (v.size() < 64) v.resize(64, 0);
	return v;
}

static void normalRun() {
	std::printf("8x8, one target, on I2cBlockTransport\n");
	SimVl53l7cx chip;
	g_i2c = LoopI2cStats();
	vl53l7cx<LoopI2c, 1> tof(params(), chip);
	check(tof.zones() == 0 && std::isnan(tof.getRange()), "nothing before the first frame");
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 3000, &firstAt);
	std::printf("        %d frames in 3 s, the first at %u ms; %u byte frames\n", n, (unsigned)firstAt, (unsigned)tof.frameBytes());
	check(tof.deviceId() == 0xF002 && tof.wrongChip() == 0, "ID 0xF0, revision 0x02");
	check(tof.ranging() && chip.isRanging() && chip.mcuBoots == 1, "booted once, ranging");
	check(chip.firmwareBytes == 86016, "the 86016 byte firmware written once");
	check(chip.badIndex == 0, "every index under 0x8000 (no SPI write bit)");
	check(g_i2c.lastAddr == 0x52 && g_i2c.largest == 4096, "address 0x29 (0x52 to the HAL); 4096 byte writes at most");
	check(chip.offsets.size() == 2 && chip.xtalks.size() == 2 && chip.configs.size() == 1,
		"offset and crosstalk for 4x4 (init), then for 8x8; the configuration once");
	if (chip.configs.empty() || !tof.ranging()) { check(false, "start-up didn't finish: the rest skipped"); return; }
	check(chip.configs[0][107] == 2 && chip.configs[0][106] == VL53L7CX_DEFAULT_CONFIGURATION[106]
		&& std::equal(chip.configs[0].begin() + 108, chip.configs[0].end(), VL53L7CX_DEFAULT_CONFIGURATION + 108),
		"ST's L7CX default configuration, byte 107 = 2 for one target");
	check(chip.refused == 0 && chip.commandsWhileRanging == 0, "every command understood; none while ranging");
	const std::vector<uint8_t> zc = host(chip, 0x5450), fq = host(chip, 0x5458), rm = host(chip, 0xAD30);
	check(zc[0] == 8 && zc[1] == 8 && fq[1] == 10, "8x8, 10 Hz");
	check(rm[1] == 1 && rm[3] == 3 && host(chip, 0xCD5C)[0] == 0, "continuous, single range 0 (at the L7CX's 0xCD5C)");
	check(chip.dci.count(0xD964) == 0 && chip.dci.count(0xD980) == 0, "nothing at the L8CX's indices");
	const std::vector<uint8_t> pipe = host(chip, 0xCF78), cfg = host(chip, 0xCD60), en = host(chip, 0xCD68);
	check(chip.dciHost(0xCF78).size() == 4 && pipe[0] == 1 && pipe[2] == 1, "pipe control: one target");
	check((uint32_t)(cfg[0] | (cfg[1] << 8)) == tof.frameBytes() && cfg[4] == 13 && tof.frameBytes() == vl53l8cx_frame_bytes(64, 1),
		"output configuration: the frame size (8x8, one target) and 13 blocks");
	check(en[0] == 0xFF && en[1] == 0x07 && en[15] == 0xC0, "every output but the motion indicator");
	check(n >= (int)(3000 - firstAt) / 100 && n <= (int)(3000 - firstAt) / 100 + 1 && firstAt < 700, "a frame every 100 ms");
	const auto& r = tof.results();
	check(r.zones == 64 && r.distance_mm[0] == 750 && r.distance_mm[63] == 750 && r.target_status[0] == 5,
		"64 zones, 750 mm, status 5");
	check(r.range_sigma_mm[5] == 3 && r.signal_per_spad[5] == 400 && r.reflectance[5] == 20 && r.ambient_per_spad[5] == 3
		&& r.nb_spads_enabled[5] == 0x1200 && r.silicon_temp_c == 31, "ST's scaling");
	check(std::fabs(tof.getRange() - 0.75f) < 1e-6f, "Rangefinder: 0.75 m");
	check(tof.corruptFrames() == 0 && tof.late() == 0, "no corrupt or late frames");
}

static void targets() {
	std::printf("four targets per zone, 4x4, 30 Hz; a negative distance\n");
	SimVl53l7cx chip;
	for (int z = 0; z < 16; ++z) {
		chip.nbTarget[z] = 2;
		chip.rawDistance[4 * z] = 4 * 600; chip.rawDistance[4 * z + 1] = 4 * 1450;
		chip.status[4 * z] = 5; chip.status[4 * z + 1] = 9; chip.status[4 * z + 2] = 0; chip.status[4 * z + 3] = 0;
	}
	chip.rawDistance[4 * 2] = -4 * 7;	// zone 2: -7 mm
	chip.nbTarget[3] = 0;
	vl53l7cx<LoopI2c, 4> tof(params(16, 30), chip);
	uint32_t firstAt = 0;
	const int n = run(tof, chip, 0, 2000, &firstAt);
	const auto& r = tof.results();
	if (chip.configs.empty() || !tof.ranging()) { check(false, "start-up didn't finish"); return; }
	check(chip.configs.size() == 1 && chip.configs[0][107] == 4, "configuration byte 107 = 4");
	check(host(chip, 0x5478)[0x0C] == 4 && host(chip, 0xCF78)[0] == 4, "firmware target count 4, pipe 4");
	check(tof.frameBytes() == vl53l8cx_frame_bytes(16, 4) && n >= (int)(2000 - firstAt) / 34, "frame size for 4x4, four targets; every 33 ms");
	check(r.zones == 16 && r.distance_mm[0] == 600 && r.distance_mm[1] == 1450 && r.target_status[1] == 9,
		"two targets in zone 0: 600 mm and 1450 mm");
	check(r.distance_mm[8] == 0, "-7 mm reported as 0, as ST's L7CX code does");
	check(r.target_status[12] == 255 && r.target_status[15] == 255 && r.target_status[16] == 5, "zone 3 has none: status 255");
}

static void faults() {
	std::printf("faults\n");
	{
		SimVl53l7cx chip; chip.present = false;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		check(run(tof, chip, 0, 3000) == 0 && !tof.ranging(), "absent (no ACK): no frames");
		chip.present = true;
		check(run(tof, chip, 3000, 5000) > 0, "plugged in: ranging");
	}
	{
		SimVl53l8cx chip;	// a VL53L8CX on the L7CX's bus
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 3000);
		check(!tof.ranging() && tof.wrongChip() >= 2 && tof.deviceId() == 0xF00C && chip.firmwareBytes == 0,
			"a VL53L8CX (revision 0x0C): refused, again after the back-off, no firmware sent");
	}
	{
		SimVl53l7cx chip; chip.neverBoots = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 2000);
		check(!tof.ranging() && chip.firmwareBytes == 0, "never boots: no firmware sent");
	}
	{
		SimVl53l7cx chip; chip.noFwAccess = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 2500);
		check(!tof.ranging() && chip.firmwareBytes == 0, "no firmware access (0x21 bit 4 never set): fails before the download");
	}
	{
		SimVl53l7cx chip; chip.corruptFirmware = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 2500);
		check(!tof.ranging() && chip.mcuBoots == 0 && chip.firmwareBytes >= 86016, "a corrupted firmware doesn't boot: fails");
	}
	{
		SimVl53l7cx chip; chip.bootError = 0x21;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		uint8_t seen = 0;
		for (uint32_t t = 0; t < 3000 && !seen; t += 10) { run(tof, chip, t, 10); seen = tof.lastError(); }
		check(!tof.ranging() && seen == 0x21 && chip.offsets.empty() && chip.mcuBoots >= 1,
			"GO2 status 1 not 0 after the MCU boot: ST's error, kept until the restart");
	}
	{
		SimVl53l7cx chip; chip.commandsHang = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 3500);
		check(!tof.ranging() && chip.offsets.empty(), "the NVM command never answered: fails");
	}
	{
		SimVl53l7cx chip; chip.laserFault = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		check(run(tof, chip, 0, 2000) > 0, "no laser safety flag read (ST's L7CX code has none)");
	}
	{
		SimVl53l7cx chip; chip.wrongSize = true;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		check(run(tof, chip, 0, 2000) == 0 && chip.starts >= 1, "the firmware's frame size differs: refused");
	}
	{
		SimVl53l7cx chip;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		g_i2c.refuse = true;
		run(tof, chip, 0, 1000);
		check(!tof.ranging() && chip.csCount == 0, "the HAL refuses: nothing sent, no frames");
		g_i2c.refuse = false;
		check(run(tof, chip, 1000, 4000) > 0, "the HAL takes them again: ranging");
	}
	{
		SimVl53l7cx chip;
		SimPins7 pins(chip);
		vl53l7cx_param_t p = params(); p.pins = &pins;
		vl53l7cx<LoopI2c, 1> tof(p, chip);
		run(tof, chip, 0, 2000);
		chip.framesStop = true;
		const int before = chip.mcuBoots;
		run(tof, chip, 2000, 900);
		chip.framesStop = false;
		run(tof, chip, 2900, 3000);
		check(tof.ranging() && pins.cycles >= 2 && chip.mcuBoots == before + 1, "frames stop: a fault, LPn cycled, booted again, ranging");
	}
	{
		SimVl53l7cx chip;
		vl53l7cx<LoopI2c, 1> tof(params(), chip);
		run(tof, chip, 0, 2000);
		chip.go2Error = true;
		run(tof, chip, 2000, 300);
		check(!tof.ranging() && tof.lastError() == 0x42, "a GO2 error in the frame status: a fault (0x42 kept)");
	}
}

static void reconfigureRun() {
	std::printf("reconfigure() while ranging: 8x8 10 Hz -> 4x4 30 Hz\n");
	SimVl53l7cx chip;
	vl53l7cx<LoopI2c, 1> tof(params(), chip);
	run(tof, chip, 0, 2000);
	tof.reconfigure(params(16, 30));
	const int n = run(tof, chip, 2000, 1000);
	check(chip.stops == 1 && chip.mcuBoots == 1 && chip.starts == 2, "ST's stop, no reboot, started again");
	check(host(chip, 0x5450)[0] == 4 && host(chip, 0x5458)[1] == 30 && n >= 20 && tof.zones() == 16, "4x4, 30 Hz, frames every 33 ms");
	check(chip.commandsWhileRanging == 0, "no command while ranging");
}

static void rtos() {
	std::printf("xvl53l7cx (CMSIS-RTOS2)\n");
	SimVl53l7cx chip;
	vl53l7cx_param_t p = params(); p.use_interrupt = true;
	xvl53l7cx<LoopI2c, 1> tof(p, chip);
	chip.onInterrupt = [&tof]() { tof.onInt(); };
	const int n = run(tof, chip, 0, 2000);
	uint32_t longest = 0; for (uint32_t w : g_os.waits) if (w > longest) longest = w;
	check(n > 0 && !g_os.waits.empty() && longest <= 100, "ranging; sleeps on its thread flag, never more than 100 ms");
	g_os.flags = 0;
	tof.onInt();
	check((g_os.flags & 0x00100000u) != 0, "onInt() sets the thread's flag (0x00100000)");
	g_os.flags = 0;
}

static void rollover() {
	std::printf("tick rollover\n");
	SimVl53l7cx chip; chip.now = 0xFFFFFC00u; chip.powerOn();
	vl53l7cx<LoopI2c, 1> tof(params(), chip);
	check(run(tof, chip, 0xFFFFFC00u, 3000) >= 24, "frames across the 32-bit ms wrap");
}

int main() {
	normalRun();
	targets();
	faults();
	reconfigureRun();
	rtos();
	rollover();
	std::printf("        sizeof: N=1 %zu, N=4 %zu bytes (with the transport)\n",
		sizeof(vl53l7cx<LoopI2c, 1>), sizeof(vl53l7cx<LoopI2c, 4>));
	std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
	return g_failures ? 1 : 0;
}
