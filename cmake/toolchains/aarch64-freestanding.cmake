# Freestanding AArch64 profile (decisions 0006, 0036): ELF objects with the aarch64
# libstdc++ 13 headers (Ubuntu's g++-aarch64-linux-gnu) in freestanding mode, linked as a
# static PIE and converted to PE32+ for UEFI (AAVMF on QEMU's virt machine).
# -mno-outline-atomics: Clang otherwise calls libgcc's __aarch64_* helpers, which a
# freestanding image does not have. No -mgeneral-regs-only: the exception entry saves the
# SIMD registers, so handlers are ordinary code.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_CXX_COMPILER /usr/bin/clang++-20)
set(CMAKE_C_COMPILER /usr/bin/clang-20)
set(CMAKE_ASM_COMPILER /usr/bin/clang-20)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_ASM_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_AR /usr/bin/llvm-ar-20)
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-20)
set(VTR_FREESTANDING ON CACHE BOOL "" FORCE)
set(VTR_LINKER /usr/bin/ld.lld-20 CACHE FILEPATH "")
# -funwind-tables, --eh-frame-hdr: every function has an unwind entry and the image a
# sorted search table, which the in-tree unwinder reads (decision 0096 items 1 and 2).
set(_f "-ffreestanding -fno-exceptions -fno-rtti -fPIE -fno-stack-protector -fno-threadsafe-statics -funwind-tables -mno-outline-atomics")
# The default pool's per-CPU states (decision 0040): one per core the platform can start
# (aarch64-uefi max_cores, 1 + aarch64::max_started_cores); the same in every translation
# unit of an image.
string(APPEND _f " -DVTR_ALLOC_MAX_CPUS=8")
set(CMAKE_CXX_FLAGS_INIT "${_f}")
set(CMAKE_C_FLAGS_INIT "${_f}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -static-pie -fuse-ld=lld -Wl,--eh-frame-hdr")
