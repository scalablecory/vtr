/* Static-PIE layout for UEFI images (decision 0006). Segments start at 0x1000 so the PE
   headers fit at RVA 0; each segment is page aligned so elf2efi maps it to one section. */
ENTRY(efi_main)
PHDRS {
  text PT_LOAD FLAGS(5);
  rodata PT_LOAD FLAGS(4);
  data PT_LOAD FLAGS(6);
  dynamic PT_DYNAMIC FLAGS(6);
}
SECTIONS {
  . = 0x1000;
  __image_start = .;
  .text : ALIGN(4096) { __text_start = .; *(.text.entry) *(.text .text.*) } :text
  . = ALIGN(4096);
  /* Page permissions (machine.cpp): text read-execute up to here, rodata read-only up to
     __data_start, everything else no-execute. */
  __rodata_start = .;
  .rodata : ALIGN(4096) { *(.rodata .rodata.*) } :rodata
  /* The unwind tables (decision 0096): the search table --eh-frame-hdr builds, the CFI
     and the LSDAs, read through these symbols by the in-tree unwinder
     (libraries/core/unwind, image_tables.cpp) and personality routine
     (libraries/core/cxxabi, except_table.cpp). */
  .eh_frame_hdr : { __eh_frame_hdr_start = .; *(.eh_frame_hdr) __eh_frame_hdr_end = .; } :rodata
  .eh_frame : { __eh_frame_start = .; *(.eh_frame) __eh_frame_end = .; } :rodata
  .gcc_except_table : { __gcc_except_table_start = .; *(.gcc_except_table .gcc_except_table.*) __gcc_except_table_end = .; } :rodata
  .rela.dyn : { *(.rela.dyn) *(.rela.*) } :rodata
  .dynsym : { *(.dynsym) } :rodata
  .dynstr : { *(.dynstr) } :rodata
  .gnu.hash : { *(.gnu.hash) } :rodata
  .hash : { *(.hash) } :rodata
  . = ALIGN(4096);
  __data_start = .;
  .data : ALIGN(4096) {
    *(.data .data.*)
    *(.data.rel.ro .data.rel.ro.*)
    *(.got .got.plt)
    . = ALIGN(8);
    __init_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*)))
    KEEP(*(.init_array))
    __init_array_end = .;
  } :data
  .dynamic : { *(.dynamic) } :data :dynamic
  .bss : ALIGN(64) { __bss_start = .; *(.bss .bss.*) *(COMMON) __bss_end = .; } :data
  . = ALIGN(4096);
  __image_end = .;
  /DISCARD/ : { *(.comment) *(.note*) *(.interp) }
}
