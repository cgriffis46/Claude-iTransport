/*
 * ram2.h — SRAM2 (32 KB at 0x10000000) for the bring-up's large fixed
 * objects, so SRAM1 keeps room.
 *
 * RAM2_BSS puts a variable in .ram2_bss: zeroed at start, before any
 * constructor runs (memory.cpp, from .preinit_array), so it behaves as a
 * .bss variable does. What SRAM2 has left after it and .ram2_noload (the
 * console's) is the FreeRTOS heap's first region (heap_5; memory.cpp).
 *
 * Nothing placed there may be a DMA buffer: the bring-up's SPI, QSPI, I2C
 * and UART transfers are all interrupt-driven. (Whether the L4's DMA reaches
 * SRAM2 at 0x10000000 wasn't checked; RM0351 not read here.)
 *
 * Empty on other targets (the host tests compile some of these files).
 */
#ifndef BRINGUP_RAM2_H
#define BRINGUP_RAM2_H

#if defined(__arm__)
#define RAM2_BSS __attribute__((section(".ram2_bss")))
#else
#define RAM2_BSS
#endif

#endif /* BRINGUP_RAM2_H */
