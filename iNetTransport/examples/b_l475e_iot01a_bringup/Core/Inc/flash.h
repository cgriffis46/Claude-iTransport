/*
 * flash.h — the bring-up's QSPI flash step (flash.cpp).
 */
#ifndef BRINGUP_FLASH_H
#define BRINGUP_FLASH_H

#include <stdint.h>

/* The MX25R6435F through QspiNorFlash, then LittleFS on it (with
 * LITTLEFS_DIR): logs what it found. Called from the bring-up thread. */
void flash_start();

/* LittleFS on the flash once mounted, else nullptr (and always without
 * LITTLEFS_DIR). Every call on it holds its lock(). */
class LittleFsNor;
LittleFsNor *flash_fs();

/* The web server's and the data log's files: LittleFS's /www, once
 * mounted; else nullptr (and always without the web HMI). */
class HttpLittleFsFiles;
HttpLittleFsFiles *flash_files();

/* The free space the data log last measured (lfs_fs_size() walks the whole
 * file system, so it isn't done each statistics line): FlashValues.usedKb
 * follows it. */
void flash_note_free(uint64_t freeBytes);

/* For the web HMI's tags: read whole, 32 bits each. */
struct FlashValues {
	bool ok;              /* the chip answered and was set up */
	uint32_t boots;       /* boot.cnt: this start's number (0 without LittleFS) */
	uint32_t usedKb;      /* LittleFS's blocks in use, KB (at start, then as the data log measures it) */
	uint32_t operations;  /* QUADSPI operations, and of those failed */
	uint32_t failures;
};
FlashValues flash_values();

/* A statistics line (from the bring-up thread's statistics). */
void flash_stats();

#endif /* BRINGUP_FLASH_H */
