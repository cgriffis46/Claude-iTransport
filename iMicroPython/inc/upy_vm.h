// The VM's life, in C (upy_port.c). MpRunner.cpp is its only caller.
#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UPY_VM_DONE = 0,        // ran to its end (or sys.exit())
    UPY_VM_STOPPED,         // upy_vm_abort()
    UPY_VM_ERROR,           // an exception the program didn't catch
    UPY_VM_NO_MEMORY,       // MemoryError, not caught
    UPY_VM_BAD_PROGRAM,     // not a .mpy this VM can load
} upy_vm_result_t;

typedef struct {
    void (*fn)(void *ctx, const char *s, size_t len);
    void *ctx;
} upy_vm_print_t;

typedef struct {
    size_t total;           // the heap MicroPython manages
    size_t used;
    size_t max_free_block;  // the largest single allocation possible
} upy_vm_mem_t;

// Where a program's bytes come from: read() fills buf with up to cap bytes
// and returns how many (0 at the end, negative when the store fails). The
// loader copies everything it keeps into the VM's heap, so the source is
// only read while the program loads.
typedef struct {
    void *ctx;
    int (*read)(void *ctx, uint8_t *buf, size_t cap);
} upy_vm_source_t;

// Runs one program on a heap of its own, in the calling thread, and returns
// when it ends. stack_top: an address near the top of this thread's stack;
// stack_limit: how much of the stack the VM may use below it before it
// raises RuntimeError (leave room for what it calls). errors gets the
// traceback of an uncaught exception or why the file wouldn't load. mem
// (optional): the heap as the program left it.
upy_vm_result_t upy_vm_run(void *heap, size_t heap_bytes,
    void *stack_top, size_t stack_limit,
    const uint8_t *mpy, size_t len,
    const upy_vm_print_t *errors,
    upy_vm_mem_t *mem);

// The same, the program read from a source (a file) while it loads.
upy_vm_result_t upy_vm_run_source(void *heap, size_t heap_bytes,
    void *stack_top, size_t stack_limit,
    const upy_vm_source_t *source,
    const upy_vm_print_t *errors,
    upy_vm_mem_t *mem);

// Before the program's thread says it runs: forgets an abort left over from
// the last program, so a stop asked for from then on is kept.
void upy_vm_clear_abort(void);

// From any thread (or an interrupt): the program stops at its next branch or
// plc call. Python can't catch it. MicroPython's flag is a plain bool, set
// as its ports set it from an interrupt (a byte store, atomic on Cortex-M).
void upy_vm_abort(void);

// Only from the VM's own thread, while a program runs (plc.cycle()).
void upy_vm_mem(upy_vm_mem_t *mem);

#ifdef __cplusplus
}
#endif
