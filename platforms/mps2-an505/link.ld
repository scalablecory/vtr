/* The MPS2 AN505 image: code in the code SRAM (Secure alias 0x10000000, where the core
   finds its vector table at reset), data in SSRAM2 (Secure alias 0x38000000). .data is
   loaded with the code and copied at reset, as from flash on a board that has it. */
/* The core reads its reset vector from the table; the ELF entry only names the image. */
ENTRY(vtr_vectors)
MEMORY
{
  CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
  RAM  (rwx) : ORIGIN = 0x38000000, LENGTH = 2M
}
SECTIONS
{
  .vectors : ALIGN(1024) { KEEP(*(.vectors)) } > CODE
  .text : { *(.text .text.*) } > CODE
  .rodata : ALIGN(4) { *(.rodata .rodata.*) } > CODE
  .init_array : ALIGN(4)
  {
    __init_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
  } > CODE
  .data : ALIGN(4)
  {
    __data_start = .;
    *(.data .data.*)
    . = ALIGN(4);
    __data_end = .;
  } > RAM AT > CODE
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4)
  {
    __bss_start = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > RAM
  /* The main stack, its bottom the limit MSPLIM enforces (hal/cortex_m). */
  .stack (NOLOAD) : ALIGN(8)
  {
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.note*) }
}
