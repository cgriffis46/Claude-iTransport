// What the Linux RTOS layer adds to FreeRTOS's and CMSIS-RTOS2's APIs: the
// settings an MCU fixes at build time (heap size, stacks), a way for a
// service to stop (SIGTERM from systemd), and figures for a status page.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The heap pvPortMalloc() serves (CMSIS-RTOS2 objects come from it too):
// a limit on what's allocated, not a block set aside. 64 MiB unless set.
// Set it before anything is allocated.
void linuxrtos_set_heap_size(size_t bytes);

// A thread's pthread stack: max(minBytes, asked x multiplier), rounded up
// to whole pages and to PTHREAD_STACK_MIN. The sizes firmware asks for
// (1-8 KB) are for 32-bit code without glibc; 64 KiB and x4 unless set.
void linuxrtos_set_stack_policy(size_t minBytes, unsigned multiplier);

// Makes osKernelStart() / vTaskStartScheduler() return. Safe from a
// signal handler (sem_post), so a SIGTERM handler can call it.
void linuxrtos_request_stop(void);
// Installs handlers for SIGTERM and SIGINT that call linuxrtos_request_stop().
int linuxrtos_stop_on_signals(void);

// Moves the tick count on by `ticks` (tests: start near the 32-bit wrap).
void linuxrtos_add_tick_offset(uint32_t ticks);

typedef struct {
    uint32_t threads;          // threads known now (created and adopted)
    uint32_t threadsCreated;   // created since start
    uint32_t createFailures;   // pthread_create() refused, or the heap
    size_t heapSize;           // the limit
    size_t heapUsed;           // allocated now
    size_t heapMinFree;        // the least ever free
    uint32_t heapFailures;     // allocations refused
} linuxrtos_stats_t;
void linuxrtos_get_stats(linuxrtos_stats_t* out);

#ifdef __cplusplus
}
#endif
