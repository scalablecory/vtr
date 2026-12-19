# Freestanding Cortex-M33 profile (phase 8's constrained profile, decision 0038): ELF
# images for QEMU's mps2-an505, no firmware, no heap, no MMU. The compiler is GCC for
# arm-none-eabi with its own libstdc++ headers in freestanding mode: on this machine
# devkitARM's (GCC 16.1), found at VTR_ARM_NONE_EABI (default /opt/devkitpro/devkitARM).
# Its multilibs have no ARMv8-M one, so libgcc (64-bit division, soft floating point) comes
# from the Thumb ARMv6-M library, whose code runs unchanged on ARMv8-M Mainline. Floating
# point is soft (the AN505's M33 has a single-precision FPU; doubles are soft either way).
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR arm)
if(NOT VTR_ARM_NONE_EABI)
  set(VTR_ARM_NONE_EABI /opt/devkitpro/devkitARM)
endif()
set(VTR_ARM_NONE_EABI ${VTR_ARM_NONE_EABI} CACHE PATH "arm-none-eabi GCC toolchain root")
set(CMAKE_CXX_COMPILER ${VTR_ARM_NONE_EABI}/bin/arm-none-eabi-g++)
set(CMAKE_C_COMPILER ${VTR_ARM_NONE_EABI}/bin/arm-none-eabi-gcc)
set(CMAKE_ASM_COMPILER ${VTR_ARM_NONE_EABI}/bin/arm-none-eabi-gcc)
set(CMAKE_AR ${VTR_ARM_NONE_EABI}/bin/arm-none-eabi-ar)
set(CMAKE_RANLIB ${VTR_ARM_NONE_EABI}/bin/arm-none-eabi-ranlib)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
# No modules (decision 0005): CMake would otherwise build GCC 16's `std` module, whose
# <execution> is not available freestanding.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
set(CMAKE_CXX_MODULE_STD OFF)
set(VTR_FREESTANDING ON CACHE BOOL "" FORCE)
# -funwind-tables: every function has an EHABI entry in .ARM.exidx, which the in-tree
# unwinder reads (decision 0096 items 1 and 2).
set(_f "-mcpu=cortex-m33 -mthumb -mfloat-abi=soft -ffreestanding -fno-stack-protector -fno-threadsafe-statics -funwind-tables")
# The constrained profile (decision 0040): one CPU (the default), and 16 KiB per-CPU arena
# chunks, so the default pool's buckets end at 7 KiB and larger frames take pages. No MMU:
# the system pages are one region that does not grow (decision 0113 item 6).
# Profile definitions must regenerate even when CMAKE_CXX_FLAGS is already cached.
add_compile_definitions(VTR_ALLOC_CPU_CHUNK_BYTES=16384 VTR_ALLOC_PAGE_CHUNK_BYTES=0)
set(CMAKE_CXX_FLAGS_INIT "${_f}")
set(CMAKE_C_FLAGS_INIT "${_f}")
execute_process(
  COMMAND ${CMAKE_C_COMPILER} -mthumb -march=armv6s-m -mfloat-abi=soft -print-libgcc-file-name
  OUTPUT_VARIABLE VTR_LIBGCC OUTPUT_STRIP_TRAILING_WHITESPACE)
set(VTR_LIBGCC ${VTR_LIBGCC} CACHE FILEPATH "libgcc for the image (ARMv6-M Thumb multilib)")
# Last on every link line, after the libraries that call its helpers.
set(CMAKE_CXX_STANDARD_LIBRARIES "${VTR_LIBGCC}")
# --no-merge-exidx-entries: every function keeps its own index entry, so the post-link
# check (tools/footprint/unwind_check.py) tells a function with no entry from one whose
# entry the linker folded into its neighbour's.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -nostartfiles -static -Wl,--no-merge-exidx-entries")
# The libraries in one group: GNU ld reads an archive once, in order, and the C++ runtime
# every image links (libraries/core/unwind and cxxabi) and the platform call each other
# (a landing pad names the personality routine; the runtime calls the platform's panic
# and the hal's register save). The DWARF profiles link with lld, which needs no group.
set(CMAKE_CXX_LINK_EXECUTABLE "<CMAKE_CXX_COMPILER> <FLAGS> <CMAKE_CXX_LINK_FLAGS> <LINK_FLAGS> <OBJECTS> -o <TARGET> -Wl,--start-group <LINK_LIBRARIES> -Wl,--end-group")
