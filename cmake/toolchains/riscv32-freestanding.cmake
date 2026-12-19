# Freestanding RV32 profile (the constrained profile on the RP2350's Hazard3 cores, decision
# 0041): ELF images for QEMU's riscv32 `virt` with no firmware (-bios none), no heap, no
# MMU. The compiler is GCC for riscv-none-elf with its own libstdc++ headers in
# freestanding mode: the xPack build (GCC 15.2), found at VTR_RISCV_NONE_ELF (default
# ~/.local/opt/xpack/xpack-riscv-none-elf-gcc-15.2.0-1).
#
# The ISA is Hazard3's as configured on the RP2350 (datasheet 3.8.1): RV32IMAC with
# Zicsr, Zifencei, Zba, Zbb, Zbs, Zbkb, Zcb and Zcmp; no floating point (ilp32, soft).
# The toolchain has no multilib for that string, so libgcc (64-bit division, soft floating
# point) comes from the rv32imc one, whose code runs unchanged on the larger ISA.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR riscv32)
if(NOT VTR_RISCV_NONE_ELF)
  set(VTR_RISCV_NONE_ELF $ENV{HOME}/.local/opt/xpack/xpack-riscv-none-elf-gcc-15.2.0-1)
endif()
set(VTR_RISCV_NONE_ELF ${VTR_RISCV_NONE_ELF} CACHE PATH "riscv-none-elf GCC toolchain root")
set(CMAKE_CXX_COMPILER ${VTR_RISCV_NONE_ELF}/bin/riscv-none-elf-g++)
set(CMAKE_C_COMPILER ${VTR_RISCV_NONE_ELF}/bin/riscv-none-elf-gcc)
set(CMAKE_ASM_COMPILER ${VTR_RISCV_NONE_ELF}/bin/riscv-none-elf-gcc)
set(CMAKE_AR ${VTR_RISCV_NONE_ELF}/bin/riscv-none-elf-ar)
set(CMAKE_RANLIB ${VTR_RISCV_NONE_ELF}/bin/riscv-none-elf-ranlib)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# No modules (decision 0005), as on Cortex-M.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_MODULE_STD OFF)
set(VTR_FREESTANDING ON CACHE BOOL "" FORCE)
set(VTR_RISCV_MARCH rv32imac_zicsr_zifencei_zba_zbb_zbs_zbkb_zcb_zcmp CACHE STRING
  "The image's ISA (Hazard3 on the RP2350)")
# -mcmodel=medany: the image links at 0x80000000 on QEMU (0x10000000 in flash on the
# RP2350), outside medlow's +-2 GiB around zero for the upper half.
# -funwind-tables, --eh-frame-hdr: every function has an unwind entry and the image a
# sorted search table, which the in-tree unwinder reads (decision 0096 items 1 and 2).
set(_f "-march=${VTR_RISCV_MARCH} -mabi=ilp32 -mcmodel=medany -ffreestanding -fno-stack-protector -fno-threadsafe-statics -funwind-tables")
# The constrained profile (decision 0040): one CPU, 16 KiB per-CPU arena chunks. No MMU: the
# system pages are one region that does not grow (decision 0113 item 6).
# Profile definitions must regenerate even when CMAKE_CXX_FLAGS is already cached.
add_compile_definitions(VTR_ALLOC_CPU_CHUNK_BYTES=16384 VTR_ALLOC_PAGE_CHUNK_BYTES=0)
set(CMAKE_CXX_FLAGS_INIT "${_f}")
set(CMAKE_C_FLAGS_INIT "${_f}")
execute_process(
  COMMAND ${CMAKE_C_COMPILER} -march=rv32imc -mabi=ilp32 -print-libgcc-file-name
  OUTPUT_VARIABLE VTR_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE)
set(VTR_LIBGCC ${VTR_LIBGCC} CACHE FILEPATH "libgcc for the image (rv32imc multilib)")
set(CMAKE_CXX_STANDARD_LIBRARIES "${VTR_LIBGCC}")
# Linked by ld.lld-20 (found through -B, as the linux-gcc preset does): the bare-metal
# GNU ld has no --eh-frame-hdr, and the unwinder needs the sorted table (decision 0096).
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -nostartfiles -static -fuse-ld=lld -B/usr/lib/llvm-20/bin/ -Wl,--eh-frame-hdr")
