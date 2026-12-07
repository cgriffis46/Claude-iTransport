/*
 * flash.h — the bring-up's QSPI flash step (flash.cpp).
 */
#ifndef BRINGUP_FLASH_H
#define BRINGUP_FLASH_H

/* The MX25R6435F through QspiNorFlash, then LittleFS on it (with
 * LITTLEFS_DIR): logs what it found. Called from the bring-up thread. */
void flash_start();

/* A statistics line (from the bring-up thread's statistics). */
void flash_stats();

#endif /* BRINGUP_FLASH_H */
