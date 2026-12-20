// Start-up for the QEMU check (mps2-an500, a Cortex-M7): the vector table,
// .data copied, .bss zeroed, the FPU on, semihosting set up, constructors,
// main(), then exit() through semihosting (QEMU ends with main's status).
#include <stdint.h>
#include <stdlib.h>

extern uint32_t __data_load, __data_start, __data_end, __bss_start, __bss_end, __stack_top;
extern void     __libc_init_array(void);
extern void     initialise_monitor_handles(void);
extern int      main(void);

// What crti.o/crtbegin.o would give (the link has -nostartfiles, so that
// librdimon's own crt0 doesn't take over): a one-image __dso_handle for the
// destructors static objects register, and empty _init/_fini (constructors
// run from .init_array).
void* __dso_handle = &__dso_handle;
void  _init(void) {}
void  _fini(void) {}

void Reset_Handler(void) {
    uint32_t* src = &__data_load;
    for (uint32_t* dst = &__data_start; dst < &__data_end;) *dst++ = *src++;
    for (uint32_t* dst = &__bss_start; dst < &__bss_end;) *dst++ = 0;
    // CP10 and CP11 full access (the FPU), as any Cortex-M7 start-up does.
    *(volatile uint32_t*)0xE000ED88 |= (0xFu << 20);
    __asm volatile("dsb\n isb");
    initialise_monitor_handles();
    __libc_init_array();
    exit(main());
}

static void Fault_Handler(void) {
    for (;;) {
    }
}

__attribute__((section(".isr_vector"), used)) static void (*const vectors[16])(void) = {
    (void (*)(void))(&__stack_top), Reset_Handler, Fault_Handler, Fault_Handler, Fault_Handler, Fault_Handler,
    Fault_Handler, 0, 0, 0, 0, Fault_Handler, Fault_Handler, 0, Fault_Handler, Fault_Handler,
};
