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
  /* Its bounds tell libraries/core/cxxabi's stdexcept.cpp which texts are the image's own. */
  .rodata : ALIGN(4) { __rodata_start = .; *(.rodata .rodata.*) __rodata_end = .; } > CODE
  /* The build id (decision 0107 item 10), as in tools/image-builder/uefi.ld. */
  .note.gnu.build-id : ALIGN(4) { __build_id_start = .; KEEP(*(.note.gnu.build-id)) __build_id_end = .; } > CODE
  /* The EHABI unwind tables (decision 0096): the index, sorted by the linker, and the
     entries too long to sit in it. */
  .ARM.extab : { __extab_start = .; *(.ARM.extab .ARM.extab.*) __extab_end = .; } > CODE
  .ARM.exidx : ALIGN(4) { __exidx_start = .; *(.ARM.exidx .ARM.exidx.*) __exidx_end = .; } > CODE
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
  /* The main stack at the top of RAM, its bottom the limit MSPLIM enforces (hal/cortex_m),
     so an overflow faults before it reaches the system pages below it. */
  .stack ORIGIN(RAM) + LENGTH(RAM) - 16K (NOLOAD) :
  {
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  /* The system pages (decision 0113 item 6): every byte from the end of .bss to the
     bottom of the main stack, installed by src/runtime.cpp. */
  __pages_start = __bss_end;
  __pages_end = __stack_bottom;
  __pages_bytes = __pages_end - __pages_start;
  ASSERT(__pages_end >= __pages_start, "mps2-an505: .bss runs into the main stack")
  /DISCARD/ : { *(.comment) *(.note*) }
}
