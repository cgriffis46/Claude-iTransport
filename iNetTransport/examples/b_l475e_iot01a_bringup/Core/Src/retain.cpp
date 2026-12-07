/*
 * retain.cpp — retained PLC tags (IEC 61131-3 VAR RETAIN) brought up: a
 * PlcTagRegistry with a few tags, PlcRetainSaver keeping the retained ones
 * in a store, restored at every start before anything else uses them.
 *
 * The store (CMake PLC_RETAIN_STORE):
 *   LITTLEFS  /plc/retain.bin on LittleFS on the QSPI flash (flash_fs()):
 *             a temporary file renamed over it. Saved at most every 10 s,
 *             for the flash's erase cycles.
 *   FRAM      two slots at the start of an SPI FRAM (MB85RS, FM25V) on the
 *             Arduino header: SPI1, SCK D13 (PA5), MISO D12 (PA6), MOSI D11
 *             (PA7), CS D10 (PA2), 3.3 V and GND (the pins from Zephyr's
 *             disco_l475_iot1 board files). LD1 shares PA5 with SCK and
 *             flickers with the traffic. SPI mode 0 at 10 MHz. Saved at every
 *             change found (looked for each loop, every 500 ms).
 *
 * The tags:
 *   Starts      UDINT  retained   one more at each start (as boot.cnt)
 *   RunSeconds  UDINT  retained   seconds powered, over all starts (read only
 *                                 to the network; restored all the same)
 *   Setpoint    REAL   retained   21.5 the first time; nothing writes it yet
 *   Heartbeat   BOOL   Output     LD2's state: never retained (refused if
 *                                 marked so), off at every start
 *
 * What it promises: the values as of the last save. The board has no
 * power-fail detection: on LittleFS a power cut can lose up to 10 s (+1 s)
 * of RunSeconds; on the FRAM up to the 500 ms loop.
 *
 * The registry allocates (std::vector, std::string) only while tags are
 * registered, here: operator new is FreeRTOS's heap (cxx_support.cpp). Not run
 * on the board.
 */

#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "flash.h"
#include "log.h"
#include "retain.h"
#include "PlcRetainSaver.h"
#include "PlcTagRegistry.h"
#include "iBlobStore.h"
#if BRINGUP_RETAIN_FRAM
#include "NvRamBlobStore.h"
#include "SpiFram.h"
#include "Stm32HalSpiBlockTransport.h"
#else
#include "LittleFsBlobStore.h"
#endif

namespace {

constexpr size_t kBlobBytes = 256;
typedef PlcRetainSaver<iBlobStore, kBlobBytes> Saver;

PlcTagRegistry *g_reg = nullptr;
Saver *g_saver = nullptr;
iBlobStore *g_store = nullptr;
uint32_t g_starts = 0;
uint32_t g_runSeconds = 0;
float g_setpoint = 21.5f;
bool g_heartbeat = false;
uint32_t g_runBase = 0;   // RunSeconds as restored
uint32_t g_t0 = 0;

const char *stateName(Saver::RestoreState s) {
	switch (s) {
		case Saver::RestoreState::NotYet: return "not yet";
		case Saver::RestoreState::Restored: return "restored";
		case Saver::RestoreState::Missing: return "nothing stored (first start)";
		case Saver::RestoreState::StoreFailed: return "STORE FAILED: retained values lost, start-up values used";
		case Saver::RestoreState::Corrupt: return "CORRUPT: retained values lost, start-up values used";
	}
	return "?";
}

#if BRINGUP_RETAIN_FRAM
void yieldTick(void *) { osDelay(1); }
uint32_t nowMs(void *) { return osKernelGetTickCount(); }   // configTICK_RATE_HZ 1000

const char *framError(SpiFram::Error e) {
	switch (e) {
		case SpiFram::Error::None: return "none";
		case SpiFram::Error::NoChip: return "no chip (RDID all 00 or FF: wiring, 3.3 V, CS on D10)";
		case SpiFram::Error::UnknownChip: return "unknown device ID";
		case SpiFram::Error::Bus: return "bus";
		case SpiFram::Error::WriteProtected: return "write protected (WP low with WPEN?)";
		case SpiFram::Error::Range: return "range";
	}
	return "?";
}

iBlobStore *framStore() {
	if (!board_spi1_init()) {
		log_printf("[retain] SPI1 init failed: no FRAM this run");
		return nullptr;
	}
	osMutexAttr_t ma = {};
	ma.name = "spi1";
	ma.attr_bits = osMutexPrioInherit;
	static osMutexId_t mutex = osMutexNew(&ma);
	static Stm32HalSpiBlockTransport bus(&hspi1, FRAM_CS_GPIO_Port, FRAM_CS_Pin, mutex);   // no DMA linked: interrupts
	SpiFram::Config c;
	c.yield = yieldTick;
	c.now = nowMs;
	static SpiFram fram(bus, c);
	if (!fram.begin()) {
		const uint8_t *id = fram.id();
		log_printf("[retain] FRAM: begin() failed: %s (RDID %02X %02X %02X %02X)", framError(fram.error()), id[0], id[1],
		           id[2], id[3]);
		return nullptr;
	}
	log_printf("[retain] FRAM: %lu KB, %u-byte addresses", static_cast<unsigned long>(fram.size() / 1024),
	           static_cast<unsigned>(fram.addressBytes()));
	NvRamBlobStore::Config sc;
	sc.base = 0;
	sc.slotBytes = 512;   // a 256 byte blob and room to grow
	static NvRamBlobStore store(fram, sc);
	return &store;
}
#else
iBlobStore *lfsStore() {
	if (flash_fs() == nullptr) {
		log_printf("[retain] no LittleFS (the flash step failed): retained tags not kept this run");
		return nullptr;
	}
	static LittleFsBlobStore store(*flash_fs(), "/plc/retain.bin");
	return &store;
}
#endif

} // namespace

void retain_start() {
	static PlcTagRegistry reg;
	g_reg = &reg;
	bool ok = reg.registerTag("Starts", g_starts, false, PlcTagAttr::Retain) &&
	          reg.registerTag("RunSeconds", g_runSeconds, false, PlcTagAttr::Retain) &&
	          reg.registerTag("Setpoint", g_setpoint, true, PlcTagAttr::Retain) &&
	          reg.registerTag("Heartbeat", g_heartbeat, false, PlcTagAttr::Output);
	// The First Law's rule, shown once: an output can't be retained.
	bool refused = !reg.registerTag("HeartbeatRetained", g_heartbeat, false, PlcTagAttr::Output | PlcTagAttr::Retain);
	if (!ok || !refused) log_printf("[retain] registering the tags failed (ok %d, output refused %d)", ok, refused);

#if BRINGUP_RETAIN_FRAM
	g_store = framStore();
	Saver::Config cfg;
	cfg.checkMs = 500;
	cfg.minIntervalMs = 0;   // FRAM: every change
#else
	g_store = lfsStore();
	Saver::Config cfg;       // LittleFS: look every 1 s, save at most every 10 s
#endif
	if (g_store == nullptr) return;
	static Saver saver(reg, *g_store, cfg);
	g_saver = &saver;

	const uint32_t t0 = osKernelGetTickCount();
	const Saver::RestoreState rs = saver.restore();
	const PlcRetainCodec::RestoreStats &st = saver.restoreStats();
	log_printf("[retain] %s in %lu ms: %u values restored, %u skipped (renamed %u, not retained %u, retyped %u), "
	           "%u new", stateName(rs), static_cast<unsigned long>(osKernelGetTickCount() - t0),
	           static_cast<unsigned>(st.restored), static_cast<unsigned>(st.noSuchTag + st.notRetained + st.mismatch),
	           static_cast<unsigned>(st.noSuchTag), static_cast<unsigned>(st.notRetained),
	           static_cast<unsigned>(st.mismatch), static_cast<unsigned>(st.absent));

	// The program's start: one more start, the run time carried on.
	++g_starts;
	g_runBase = g_runSeconds;
	g_t0 = osKernelGetTickCount();
	char sp[24];
	log_num(g_setpoint, 1, sp);
	log_printf("[retain] start %lu, run %lu s so far, setpoint %s", static_cast<unsigned long>(g_starts),
	           static_cast<unsigned long>(g_runSeconds), sp);
}

void retain_poll(uint32_t now) {
	if (g_saver == nullptr) return;
	// The program writes its own variables, as a control program does; the
	// saver sees the change by comparing.
	g_runSeconds = g_runBase + (now - g_t0) / 1000;
	g_heartbeat = HAL_GPIO_ReadPin(LED_GPIO_Port, LED_Pin) == GPIO_PIN_SET;
	g_saver->poll(now);
}

void retain_stats() {
	if (g_saver == nullptr) return;
	const Saver::Stats &s = g_saver->stats();
	log_printf("[stats] retain: start %lu, run %lu s, %lu saves (%lu failed), %lu changes found, %u bytes, %s",
	           static_cast<unsigned long>(g_starts), static_cast<unsigned long>(g_runSeconds),
	           static_cast<unsigned long>(s.saves), static_cast<unsigned long>(s.saveFailures),
	           static_cast<unsigned long>(s.changes), static_cast<unsigned>(g_saver->savedBytes()),
	           g_saver->pending() ? "a change waiting" : "saved");
}
