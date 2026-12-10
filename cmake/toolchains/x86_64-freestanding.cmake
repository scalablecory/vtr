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
set(_f "-ffreestanding -fno-exceptions -fno-rtti -mno-red-zone -fPIE -fno-stack-protector -fno-threadsafe-statics -fno-asynchronous-unwind-tables -mcmodel=small")
# The default pool's per-CPU states (decision 0040): one per core the platform can start
# (x86_64-uefi max_cores); the same in every translation unit of an image.
string(APPEND _f " -DVTR_ALLOC_MAX_CPUS=16")
set(CMAKE_CXX_FLAGS_INIT "${_f}")
set(CMAKE_C_FLAGS_INIT "${_f}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-nostdlib -static-pie -fuse-ld=lld")
