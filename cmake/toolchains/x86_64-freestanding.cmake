# Freestanding x86-64 profile (decision 0006): ELF objects with the host libstdc++ 14
# headers in freestanding mode, linked as a static PIE and converted to PE32+ for UEFI.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_CXX_COMPILER /usr/bin/clang++-20)
set(CMAKE_C_COMPILER /usr/bin/clang-20)
set(CMAKE_ASM_COMPILER /usr/bin/clang-20)
set(CMAKE_CXX_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_C_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET x86_64-linux-gnu)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_AR /usr/bin/llvm-ar-20)
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-20)
set(VTR_FREESTANDING ON CACHE BOOL "" FORCE)
set(VTR_LINKER /usr/bin/ld.lld-20 CACHE FILEPATH "")
# -funwind-tables, --eh-frame-hdr: every function has an unwind entry and the image a
# sorted search table, which the in-tree unwinder reads (decision 0096 items 1 and 2).
set(_f "-ffreestanding -fno-exceptions -fno-rtti -mno-red-zone -fPIE -fno-stack-protector -fno-threadsafe-statics -funwind-tables -mcmodel=small")
# The cores the platform can start (x86_64-uefi max_cores) and the default pool's per-CPU
# states (decision 0040), one per core; the same in every translation unit of a build.
# -DVTR_MAX_CORES=1 (the kvm-x86_64-1core preset) builds a single-core profile whose
# allocators have no multi-core path or atomics (review CA-4).
if(NOT DEFINED VTR_MAX_CORES)
  set(VTR_MAX_CORES 16)
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES VTR_MAX_CORES)
string(APPEND _f " -DVTR_MAX_CORES=${VTR_MAX_CORES} -DVTR_ALLOC_MAX_CPUS=${VTR_MAX_CORES}")
set(CMAKE_CXX_FLAGS_INIT "${_f}")
set(CMAKE_C_FLAGS_INIT "${_f}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -static-pie -fuse-ld=lld -Wl,--eh-frame-hdr")
