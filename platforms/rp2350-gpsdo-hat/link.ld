/* The GPSDO HAT's RP2350 image: executed in place from the QSPI flash (XIP at 0x10000000),
   data in SRAM (0x20000000; SRAM0 to SRAM7, 512 KiB, the two 4 KiB scratch banks left
   alone). The boot ROM finds the IMAGE_DEF block within the image's first 4 KiB and,
   with no ENTRY_POINT or VECTOR_TABLE item in it, enters through the vector table at the
   image's start (RP2350 datasheet 5.9.5; design/hardware/gpsdo-hat-research/f1-rp2350.md).

   The budget (plan item F3, the constrained profile's): flash, half of a 2 MiB part (an
   A/B pair of slots, decision D10), of which the image may use 256 KiB; RAM 128 KiB
   (a quarter of the SRAM: the rest is the update's buffers and headroom). The link fails
   past either. */
ENTRY(vtr_vectors)
MEMORY
{
  FLASH (rx) : ORIGIN = 0x10000000, LENGTH = 1M
  RAM  (rwx) : ORIGIN = 0x20000000, LENGTH = 512K
}
SECTIONS
{
  .vectors : ALIGN(256) { KEEP(*(.vectors)) } > FLASH
  .image_def : ALIGN(4) { KEEP(*(.image_def)) } > FLASH
  .text : { *(.text .text.*) } > FLASH
  /* Its bounds tell libraries/core/cxxabi's stdexcept.cpp which texts are the image's own. */
  .rodata : ALIGN(4) { __rodata_start = .; *(.rodata .rodata.*) __rodata_end = .; } > FLASH
  /* The build id (decision 0107 item 10), as in tools/image-builder/uefi.ld. */
  .note.gnu.build-id : ALIGN(4) { __build_id_start = .; KEEP(*(.note.gnu.build-id)) __build_id_end = .; } > FLASH
  /* The EHABI unwind tables (decision 0096): the index, sorted by the linker, and the
     entries too long to sit in it; counted in the flash budget. */
  .ARM.extab : { __extab_start = .; *(.ARM.extab .ARM.extab.*) __extab_end = .; } > FLASH
  .ARM.exidx : ALIGN(4) { __exidx_start = .; *(.ARM.exidx .ARM.exidx.*) __exidx_end = .; } > FLASH
  .init_array : ALIGN(4)
  {
    __init_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
  } > FLASH
  .data : ALIGN(4)
  {
    __data_start = .;
    *(.data .data.*)
    . = ALIGN(4);
    __data_end = .;
  } > RAM AT > FLASH
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4)
  {
    __bss_start = .;
    *(.bss .bss.* COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > RAM
  /* The main stack, its bottom the limit MSPLIM enforces. */
  .stack (NOLOAD) : ALIGN(8)
  {
    __stack_bottom = .;
    . += 16K;
    __stack_top = .;
  } > RAM
  __flash_used = __data_load + SIZEOF(.data) - ORIGIN(FLASH);
  __ram_used = __stack_top - ORIGIN(RAM);
  /DISCARD/ : { *(.comment) *(.note*) }
}
ASSERT(ADDR(.image_def) - ORIGIN(FLASH) < 4K, "IMAGE_DEF must lie within the first 4 KiB")
ASSERT(__flash_used <= 256K, "gpsdo-hat image: over its flash budget of 256 KiB")
ASSERT(__ram_used <= 128K, "gpsdo-hat image: over its RAM budget of 128 KiB")
