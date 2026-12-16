/* The riscv32 virt image: QEMU loads the ELF (-bios none) and the hart starts at the
   bottom of DRAM, 0x80000000, where _start is. Code and read-only data stand in for the
   RP2350's flash; .data loads with them and is copied at reset, as from flash. RAM is
   kept to 512 KiB, within the RP2350's 520 KiB of SRAM, so an image that fits here fits
   there. */
ENTRY(_start)
MEMORY
{
  CODE (rx)  : ORIGIN = 0x80000000, LENGTH = 4M
  RAM  (rwx) : ORIGIN = 0x80400000, LENGTH = 512K
}
SECTIONS
{
  .text : { KEEP(*(.text.vtr_start)) *(.text .text.*) } > CODE
  .rodata : ALIGN(4) { *(.rodata .rodata.* .srodata .srodata.*) } > CODE
  /* The build id (decision 0107 item 10), as in tools/image-builder/uefi.ld. */
  .note.gnu.build-id : ALIGN(4) { __build_id_start = .; KEEP(*(.note.gnu.build-id)) __build_id_end = .; } > CODE
  /* The unwind tables (decision 0096): the search table --eh-frame-hdr builds, the CFI
     and the LSDAs, read through these symbols by the in-tree unwinder
     (libraries/core/unwind, image_tables.cpp) and personality routine
     (libraries/core/cxxabi, except_table.cpp). */
  .eh_frame_hdr : ALIGN(4) { __eh_frame_hdr_start = .; *(.eh_frame_hdr) __eh_frame_hdr_end = .; } > CODE
  .eh_frame : ALIGN(4) { __eh_frame_start = .; *(.eh_frame) __eh_frame_end = .; } > CODE
  .gcc_except_table : { __gcc_except_table_start = .; *(.gcc_except_table .gcc_except_table.*) __gcc_except_table_end = .; } > CODE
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
    *(.data .data.* .sdata .sdata.*)
    . = ALIGN(4);
    __data_end = .;
  } > RAM AT > CODE
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4)
  {
    __bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > RAM
  /* The main stack above its guard: PMP entry 0 makes the guard inaccessible
     (hal/riscv), so it is aligned to its size, a power of two. */
  .stack (NOLOAD) : ALIGN(512)
  {
    __stack_guard = .;
    . += 512;
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  /DISCARD/ : { *(.comment) *(.note*) *(.riscv.attributes) }
}
