/* A Raspberry Pi Pico 2's image: code in the flash (4 MB at 0x10000000, RP2350 datasheet
   2.2.3; Pico 2 datasheet for its size), where the boot ROM finds the vector table and the
   IMAGE_DEF block, data in the chip's striped SRAM (512 KB). .data is loaded with the code and
   copied at reset. The two 4 KB banks after the striped SRAM are left alone.
   Mirrored in platforms/mps2-an505/link.ld but for the addresses, .image_def, .pico2_lists and
   .noinit: change both. */
/* The boot ROM reads the reset vector from the table. The ELF's entry is for a debugger that
   starts a program there. */
ENTRY(vtr_pico2_reset)
MEMORY
{
  CODE (rx)  : ORIGIN = 0x10000000, LENGTH = 4M
  /* The tests boot the start-up on QEMU's mps2-an505, which has its memory elsewhere. */
  RAM  (rwx) : ORIGIN = DEFINED(vtr_test_ram) ? vtr_test_ram : 0x20000000, LENGTH = 512K
}
SECTIONS
{
  .vectors : ALIGN(1024) { KEEP(*(.vectors)) } > CODE
  .image_def : ALIGN(4) { __image_def = .; KEEP(*(.image_def)) } > CODE
  .text : { *(.text .text.*) } > CODE
  /* The levels that the program's list gives its pins, for the start-up (src/board.cpp): each
     vtr::pico2::detail::listed_levels<...> of hal/pico2's rest.hpp that start() refers to. */
  .pico2_lists : ALIGN(4) {
    __pico2_lists_start = .;
    *(.rodata._ZN3vtr5pico26detail13listed_levelsI*)
    __pico2_lists_end = .;
  } > CODE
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
  /* What no start-up writes: a program's last words, for the next one (src/serving.cpp). */
  .noinit (NOLOAD) : ALIGN(4)
  {
    *(.noinit .noinit.*)
    . = ALIGN(4);
    __noinit_end = .;
  } > RAM
  /* The main stack at the top of RAM, its bottom the limit that MSPLIM enforces, so an
     overflow faults before it reaches the system pages below it. */
  .stack ORIGIN(RAM) + LENGTH(RAM) - 16K (NOLOAD) :
  {
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  /* The system pages (decision 0113 item 6): every byte from the end of .noinit to the
     bottom of the main stack, installed by src/runtime.cpp. */
  __pages_start = __noinit_end;
  __pages_end = __stack_bottom;
  __pages_bytes = __pages_end - __pages_start;
  ASSERT(__pages_end >= __pages_start, "rp2350-pico2: the static objects run into the stack")
  ASSERT(ADDR(.noinit) >= __bss_end && ADDR(.noinit) + SIZEOF(.noinit) <= __pages_start,
         "rp2350-pico2: .noinit lies where the start-up or the allocator writes")
  ASSERT(__image_def + 20 <= ORIGIN(CODE) + 4K,
         "rp2350-pico2: the boot ROM looks for the IMAGE_DEF in the first 4 KB")
  /DISCARD/ : { *(.comment) *(.note*) }
}
