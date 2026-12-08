/*
 * memory.cpp — SRAM2's zeroed section and the FreeRTOS heap's two regions.
 *
 * Both are set up from .preinit_array: newlib's __libc_init_array runs it
 * after the startup code has copied .data and zeroed .bss, and before the
 * constructors (.init_array), so no constructor sees a .ram2_bss object
 * that isn't zeroed or a heap that isn't defined. heap_5 asserts on a
 * pvPortMalloc() before vPortDefineHeapRegions().
 *
 * The heap: SRAM2 from the end of its sections to its end (the linker
 * script's _ram2_heap_start/_ram2_heap_end; at least BRINGUP_HEAP_SRAM2,
 * checked when linking), then configTOTAL_HEAP_SIZE - BRINGUP_HEAP_SRAM2 in
 * SRAM1. Regions in address order, as heap_5 requires. So the heap is at
 * least configTOTAL_HEAP_SIZE; xPortGetFreeHeapSize() and the minimum ever
 * free cover both regions. A block never spans the two.
 */

#include <stdint.h>
#include <string.h>
#include "FreeRTOS.h"
#include "portable.h"

#ifndef BRINGUP_HEAP_SRAM2
#error "BRINGUP_HEAP_SRAM2 (FreeRTOSConfig.h): the heap planned in SRAM2"
#endif

#define BRINGUP_STR2(x) #x
#define BRINGUP_STR(x) BRINGUP_STR2(x)
// The planned SRAM2 heap as an absolute symbol, for the linker script's check.
__asm__(".global _ram2_heap_min\n\t.equ _ram2_heap_min, " BRINGUP_STR(BRINGUP_HEAP_SRAM2));

extern "C" {
extern uint8_t _sram2_bss[];
extern uint8_t _eram2_bss[];
extern uint8_t _ram2_heap_start[];
extern uint8_t _ram2_heap_end[];
}

namespace {

static_assert(configTOTAL_HEAP_SIZE > BRINGUP_HEAP_SRAM2, "the heap in SRAM1 would be empty");
alignas(8) uint8_t g_heap1[configTOTAL_HEAP_SIZE - BRINGUP_HEAP_SRAM2];

void memoryInit() {
	memset(_sram2_bss, 0, static_cast<size_t>(_eram2_bss - _sram2_bss));
	static const HeapRegion_t regions[] = {
		{_ram2_heap_start, static_cast<size_t>(_ram2_heap_end - _ram2_heap_start)},
		{g_heap1, sizeof g_heap1},
		{nullptr, 0},
	};
	vPortDefineHeapRegions(regions);
}

__attribute__((section(".preinit_array"), used)) void (*g_memoryInit)() = memoryInit;

}  // namespace
