/*
 * retain.h — the bring-up's retained PLC tags (retain.cpp), with
 * -DPLC_RETAIN=ON: PLCTransport's PlcTagRegistry, PlcRetainCodec and
 * PlcRetainSaver, on LittleFS on the QSPI flash or on an SPI FRAM on the
 * Arduino header (PLC_RETAIN_STORE).
 */
#ifndef BRINGUP_RETAIN_H
#define BRINGUP_RETAIN_H

#include <stdint.h>

/* Registers the tags and restores the retained ones. Call from the bring-up
 * thread after flash_start() (LittleFS mounted) and before anything else
 * that reads or writes the tags starts: the clock, the sensors, the log,
 * Wi-Fi and the servers. */
void retain_start();

/* The program's part and the saver: from the bring-up thread's loop. */
void retain_poll(uint32_t nowMs);

/* A statistics line. */
void retain_stats();

#endif /* BRINGUP_RETAIN_H */
