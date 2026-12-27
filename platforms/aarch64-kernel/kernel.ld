/* AArch64 kernel image (decision 0050): a static PIE linked at 0 that relocates itself
   wherever the firmware loaded it (the arm64 Image header asks for text_offset 0x80000,
   anywhere in RAM). The header is the first thing in the file; llvm-objcopy -O binary
   makes the image (kernel8.img). Each segment is page aligned for the image's own page
   permissions (hal/aarch64 setup): text read-execute, rodata read-only, the rest
   read-write no-execute. */
ENTRY(vtr_kernel_header)
PHDRS {
  text PT_LOAD FLAGS(5);
  rodata PT_LOAD FLAGS(4);
  data PT_LOAD FLAGS(6);
  dynamic PT_DYNAMIC FLAGS(6);
}
SECTIONS {
  . = 0;
  __image_start = .;
  .text : { __text_start = .; KEEP(*(.text.header)) *(.text.entry) *(.text .text.*) } :text
  . = ALIGN(4096);
  __rodata_start = .;
  /* Its end: as in tools/image-builder/uefi.ld. */
  .rodata : ALIGN(4096) { *(.rodata .rodata.*) __rodata_end = .; } :rodata
  /* The build id (decision 0107 item 10), as in tools/image-builder/uefi.ld. */
  .note.gnu.build-id : { __build_id_start = .; KEEP(*(.note.gnu.build-id)) __build_id_end = .; } :rodata
  /* The unwind tables (decision 0096): the search table --eh-frame-hdr builds, the CFI
     and the LSDAs, read through these symbols by the in-tree unwinder
     (libraries/core/unwind, image_tables.cpp) and personality routine
     (libraries/core/cxxabi, except_table.cpp). */
  .eh_frame_hdr : { __eh_frame_hdr_start = .; *(.eh_frame_hdr) __eh_frame_hdr_end = .; } :rodata
  .eh_frame : { __eh_frame_start = .; *(.eh_frame) __eh_frame_end = .; } :rodata
  .gcc_except_table : { __gcc_except_table_start = .; *(.gcc_except_table .gcc_except_table.*) __gcc_except_table_end = .; } :rodata
  .rela.dyn : { __rela_start = .; *(.rela.dyn) *(.rela.*) __rela_end = .; } :rodata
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
  .bss (NOLOAD) : ALIGN(64) { __bss_start = .; *(.bss .bss.*) *(COMMON) . = ALIGN(16); __bss_end = .; } :data
  . = ALIGN(4096);
  __image_end = .;
  __image_size = __image_end - __image_start;
  /* The embedded name table (decision 0107 item 10): defined only when the image refers to
     it (uefi-common's frame_names.cpp, unless NO_TRACE_NAMES), and then
     tools/image-builder/kernel_names.py appends the table here, after the .img's bytes and
     its bss, and counts it in the header's image size, which the platform's entry.cpp takes
     as the image's end. Past every segment, so no address depends on its size. */
  PROVIDE(__trace_names = __image_end);
  /DISCARD/ : { *(.comment) *(.note*) *(.interp) }
}
