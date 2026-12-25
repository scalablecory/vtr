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
  /* Its bounds tell libraries/core/cxxabi's stdexcept.cpp which texts are the image's own. */
  .rodata : ALIGN(4) { __rodata_start = .; *(.rodata .rodata.* .srodata .srodata.*) __rodata_end = .; } > CODE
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
  /* The main stack at the top of RAM, above its guard: PMP entry 0 makes the guard
     inaccessible (hal/riscv), so it is aligned to its size, a power of two (the top of
     RAM less the stack's 16 KiB is). */
  .stack ORIGIN(RAM) + LENGTH(RAM) - 16K - 512 (NOLOAD) :
  {
    __stack_guard = .;
    . += 512;
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  ASSERT(__stack_guard % 512 == 0, "riscv32-virt: the stack guard is not aligned to its size")
  /* The system pages (decision 0113 item 6): every byte from the end of .bss to the
     stack's guard, installed by src/runtime.cpp. */
  __pages_start = __bss_end;
  __pages_end = __stack_guard;
  __pages_bytes = __pages_end - __pages_start;
  ASSERT(__pages_end >= __pages_start, "riscv32-virt: .bss runs into the stack guard")
  /DISCARD/ : { *(.comment) *(.note*) *(.riscv.attributes) }
}
