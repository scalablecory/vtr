# Hosted AArch64 Linux (phase 8): Clang 20 cross-compiling against the aarch64 GCC 13
# runtime and libstdc++ 13 headers (Ubuntu's g++-aarch64-linux-gnu), tests run under
# qemu-aarch64 user mode. Weak memory ordering, the double FMA every AArch64 core has and
# 64-byte cache lines are exercised on the host this way; the bare-metal AArch64 image is
# the separate qemu-virt work.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_CXX_COMPILER /usr/bin/clang++-20)
set(CMAKE_C_COMPILER /usr/bin/clang-20)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_AR /usr/bin/llvm-ar-20)
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-20)
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# <print> came with GCC 14's library: vtr_example leaves out the examples that include it.
if(NOT EXISTS /usr/aarch64-linux-gnu/include/c++/14/print)
  set(VTR_NO_STD_PRINT TRUE)
endif()
set(CMAKE_CROSSCOMPILING_EMULATOR /usr/bin/qemu-aarch64;-L;/usr/aarch64-linux-gnu)
