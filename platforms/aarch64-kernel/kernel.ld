/* AArch64 kernel image (decision 0048): a static PIE linked at 0 that relocates itself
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
  .rodata : ALIGN(4096) { *(.rodata .rodata.*) } :rodata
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
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.interp) }
}
