/* QEMU's mps2-an500 (Cortex-M7): code in ZBT SSRAM1 (4 MB at 0), everything
   else in the 16 MB PSRAM at 0x60000000: data, bss, then the heap growing up
   towards the stack at the top (librdimon's _sbrk stops at the stack). */
ENTRY(Reset_Handler)
MEMORY
{
  CODE (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
  RAM  (rwx) : ORIGIN = 0x60000000, LENGTH = 16M
}
SECTIONS
{
  .text : {
    KEEP(*(.isr_vector))
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
    __preinit_array_start = .; KEEP(*(.preinit_array)) __preinit_array_end = .;
    __init_array_start = .; KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array)) __init_array_end = .;
    __fini_array_start = .; KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array)) __fini_array_end = .;
    KEEP(*(.init)) KEEP(*(.fini))
  } > CODE
  .ARM.extab : { *(.ARM.extab* .gnu.linkonce.armextab.*) } > CODE
  .ARM.exidx : { __exidx_start = .; *(.ARM.exidx*) __exidx_end = .; } > CODE
  __data_load = LOADADDR(.data);
  .data : { . = ALIGN(4); __data_start = .; *(.data .data.*) *(.got .got.*) . = ALIGN(4); __data_end = .; } > RAM AT > CODE
  .bss (NOLOAD) : { . = ALIGN(4); __bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(4); __bss_end = .; } > RAM
  . = ALIGN(8);
  end = .;
  __stack_top = ORIGIN(RAM) + LENGTH(RAM);
}
