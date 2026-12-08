/*
 * flash.cpp — the B-L475E-IOT01A's QSPI flash (the Macronix MX25R6435F, 8
 * MB, on QUADSPI) brought up: QspiNorFlash over Stm32QspiBus, then, when the
 * firmware is built with LITTLEFS_DIR (BRINGUP_LITTLEFS), LittleFS on the
 * whole chip with a boot counter in "boot.cnt". The web server (web.cpp)
 * serves its pages from the same file system, from its client threads, and
 * the data log (datalog.cpp) appends to it from the bring-up thread: every
 * LittleFS call holds the file system's lock (an osMutex here). Both go
 * through one HttpLittleFsFiles on /www (flash_files()), which keeps an
 * append off a file being downloaded.
 *
 * The flash's waits yield with osDelay(1): the bring-up thread sleeps a tick
 * while the peripheral works (a status poll, an erase), so a 4 KB erase
 * costs its own time (tens of ms) and a short command about a tick. Nothing
 * wakes the thread early from the QSPI interrupt yet.
 */

#include <stdio.h>
#include <string.h>
#include "main.h"
#include "cmsis_os2.h"
#include "board.h"
#include "flash.h"
#include "log.h"
#include "ram2.h"
#include "Stm32QspiBus.h"
#include "QspiNorFlash.h"
#if BRINGUP_LITTLEFS
#include "LittleFsNor.h"
#if BRINGUP_WEB
#include "HttpLittleFsFiles.h"
#endif
#endif

namespace {

Stm32QspiBus *g_bus = nullptr;
QspiNorFlash *g_flash = nullptr;
uint32_t g_boots = 0;
uint32_t g_usedKb = 0;
#if BRINGUP_LITTLEFS
LittleFsNor *g_fs = nullptr;
#if BRINGUP_WEB
HttpLittleFsFiles *g_files = nullptr;
#endif
uint32_t g_totalKb = 0;

// LittleFS's lock on a CMSIS-RTOS2 mutex. Held only around file system
// calls, whose flash waits all have timeouts, so lock() waits without one.
class OsLock : public iLock {
public:
	bool begin() {
		osMutexAttr_t a = {};
		a.name = "lfs";
		a.attr_bits = osMutexPrioInherit;
		m_ = osMutexNew(&a);
		return m_ != nullptr;
	}
	void lock() override { osMutexAcquire(m_, osWaitForever); }
	void unlock() override { osMutexRelease(m_); }

private:
	osMutexId_t m_ = nullptr;
};
OsLock g_lock;

// LittleFS's blocks in use, in KB (lfs_fs_size() walks the file system).
void measureUsed(LittleFsNor &fs) {
	iLockGuard g(fs.lock());
	const lfs_ssize_t used = lfs_fs_size(fs.lfs());
	if (used >= 0) g_usedKb = static_cast<uint32_t>(used) * fs.blockSize() / 1024;
}
#endif

void yieldTick(void *) { osDelay(1); }
uint32_t nowMs(void *) { return osKernelGetTickCount(); }   // configTICK_RATE_HZ 1000

const char *errorName(QspiNorFlash::Error e) {
	switch (e) {
		case QspiNorFlash::Error::None: return "none";
		case QspiNorFlash::Error::NoChip: return "no chip";
		case QspiNorFlash::Error::Bus: return "bus (the QUADSPI peripheral failed or never finished)";
		case QspiNorFlash::Error::WriteProtected: return "write protected (status register not written)";
		case QspiNorFlash::Error::Timeout: return "timeout (the chip stayed busy)";
		case QspiNorFlash::Error::Range: return "range";
		case QspiNorFlash::Error::ProgramFailed: return "program failed";
		case QspiNorFlash::Error::EraseFailed: return "erase failed";
		case QspiNorFlash::Error::TooBig: return "too big (over 16 MB)";
	}
	return "?";
}

#if BRINGUP_LITTLEFS
// LFS_NO_MALLOC: the open file brings its own cache.
uint8_t g_fileBuf[LittleFsNor::kCacheBytes];

int openFile(lfs_t *lfs, lfs_file_t *f, const char *name, int flags) {
	static struct lfs_file_config fc;
	memset(&fc, 0, sizeof fc);
	fc.buffer = g_fileBuf;
	return lfs_file_opencfg(lfs, f, name, flags, &fc);
}

// boot.cnt: four bytes, the number of starts, one more each time.
void bootCount(LittleFsNor &fs) {
	iLockGuard g(fs.lock());
	lfs_t *lfs = fs.lfs();
	lfs_file_t f;
	uint32_t n = 0;
	int err = openFile(lfs, &f, "boot.cnt", LFS_O_RDWR | LFS_O_CREAT);
	if (err < 0) {
		log_printf("[flash] boot.cnt: open failed (%d)", err);
		return;
	}
	const lfs_ssize_t got = lfs_file_read(lfs, &f, &n, sizeof n);
	if (got != static_cast<lfs_ssize_t>(sizeof n)) n = 0;   // new (or cut short): start again
	++n;
	bool ok = lfs_file_rewind(lfs, &f) == 0 &&
	          lfs_file_write(lfs, &f, &n, sizeof n) == static_cast<lfs_ssize_t>(sizeof n);
	err = lfs_file_close(lfs, &f);   // the data reaches the flash here
	if (ok && err == 0) {
		g_boots = n;
		log_printf("[flash] boot.cnt: start number %lu", static_cast<unsigned long>(n));
	} else {
		log_printf("[flash] boot.cnt: write failed (close %d)", err);
	}
}
#endif

} // namespace

void flash_start() {
	if (!board_qspi_ok()) {
		log_printf("[flash] HAL_QSPI_Init failed: no QSPI flash this run");
		return;
	}
	static Stm32QspiBus bus(&hqspi, Stm32QspiBus::Prescalers{2, 1});   // 26.7 MHz, then 40 MHz
	QspiNorFlash::Config c;
	c.yield = yieldTick;
	c.now = nowMs;
	static QspiNorFlash flash(bus, c);
	g_bus = &bus;

	uint32_t t0 = osKernelGetTickCount();
	if (!flash.begin()) {
		log_printf("[flash] begin() failed: %s, JEDEC ID %06lX", errorName(flash.error()),
		           static_cast<unsigned long>(flash.jedecId()));
		if (flash.error() == QspiNorFlash::Error::NoChip) {
			log_printf("[flash]   nothing answered 9Fh: QUADSPI's pins (PE10..PE15, AF10), its clock, the chip's 3.3 V");
		}
		return;
	}
	g_flash = &flash;
	log_printf("[flash] JEDEC ID %06lX, %lu KB, %s, %s, %lu status write(s), ready in %lu ms",
	           static_cast<unsigned long>(flash.jedecId()), static_cast<unsigned long>(flash.size() / 1024),
	           flash.quadMode() ? "quad I/O" : "one line",
	           flash.highPerformance() ? "high performance, 40 MHz" : "26.7 MHz",
	           static_cast<unsigned long>(flash.statusWrites()),
	           static_cast<unsigned long>(osKernelGetTickCount() - t0));

#if BRINGUP_LITTLEFS
	if (!g_lock.begin()) {
		log_printf("[flash] no mutex for LittleFS (FreeRTOS heap): no file system");
		return;
	}
	LittleFsNor::Config fc;   // the whole chip
	fc.lock = &g_lock;
	RAM2_BSS static LittleFsNor fs(flash, fc);
	t0 = osKernelGetTickCount();
	if (!fs.mount()) {
		log_printf("[flash] LittleFS: mount failed (%d), flash error %s", fs.error(), errorName(flash.error()));
		return;
	}
	g_fs = &fs;
	lfs_ssize_t used;
	{
		iLockGuard g(fs.lock());
		used = lfs_fs_size(fs.lfs());
	}
	log_printf("[flash] LittleFS mounted in %lu ms (%lu erases, %lu programs: a first start formats): "
	           "%ld of %lu blocks of %lu B in use",
	           static_cast<unsigned long>(osKernelGetTickCount() - t0), static_cast<unsigned long>(fs.erases()),
	           static_cast<unsigned long>(fs.programs()), static_cast<long>(used),
	           static_cast<unsigned long>(fs.blockCount()), static_cast<unsigned long>(fs.blockSize()));
	bootCount(fs);
	measureUsed(fs);
	g_totalKb = static_cast<uint32_t>(static_cast<uint64_t>(fs.blockCount()) * fs.blockSize() / 1024);
#if BRINGUP_WEB
	RAM2_BSS static HttpLittleFsFiles files(fs, "/www");
	g_files = &files;
#endif
#else
	log_printf("[flash] built without LITTLEFS_DIR: no file system");
#endif
}

LittleFsNor *flash_fs() {
#if BRINGUP_LITTLEFS
	return g_fs;
#else
	return nullptr;
#endif
}

HttpLittleFsFiles *flash_files() {
#if BRINGUP_LITTLEFS && BRINGUP_WEB
	return g_files;
#else
	return nullptr;
#endif
}

void flash_note_free(uint64_t freeBytes) {
#if BRINGUP_LITTLEFS
	const uint32_t freeKb = static_cast<uint32_t>(freeBytes / 1024);
	if (freeKb <= g_totalKb) g_usedKb = g_totalKb - freeKb;
#else
	(void)freeBytes;
#endif
}

FlashValues flash_values() {
	FlashValues v = {};
	v.ok = g_flash != nullptr;
	v.boots = g_boots;
	v.usedKb = g_usedKb;
	if (g_bus != nullptr) {
		const Stm32QspiBus::Stats s = g_bus->stats();
		v.operations = s.operations;
		v.failures = s.failures;
	}
	return v;
}

void flash_stats() {
	if (g_bus == nullptr) return;
	const Stm32QspiBus::Stats s = g_bus->stats();
	log_printf("[stats] flash: %lu operations, %lu failed, %lu aborted, %lu HAL errors, %lu re-inits%s",
	           static_cast<unsigned long>(s.operations), static_cast<unsigned long>(s.failures),
	           static_cast<unsigned long>(s.aborts), static_cast<unsigned long>(s.halErrors),
	           static_cast<unsigned long>(s.reinits), g_flash == nullptr ? " (no flash)" : "");
}
