# WebAssembly for a browser (decision 0238): wasm32, freestanding, with the machine's
# libstdc++ 14 headers, compiled by Clang and linked by wasm-ld. A module is made by
# vtr_wasm_module (cmake/vtr-wasm.cmake), which has the linker's options.
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_CXX_COMPILER /usr/bin/clang++-20)
set(CMAKE_C_COMPILER /usr/bin/clang-20)
set(CMAKE_CXX_COMPILER_TARGET wasm32-unknown-unknown)
set(CMAKE_C_COMPILER_TARGET wasm32-unknown-unknown)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_AR /usr/bin/llvm-ar-20)
set(CMAKE_RANLIB /usr/bin/llvm-ranlib-20)
set(VTR_FREESTANDING ON CACHE BOOL "" FORCE)
# The C headers under libstdc++'s are glibc's for this machine; wasm32/ has the one that they
# lack for a target of 32 bits.
set(_f "-ffreestanding -fwasm-exceptions -fno-threadsafe-statics -nostdinc++")
string(APPEND _f " -isystem ${CMAKE_CURRENT_LIST_DIR}/wasm32")
string(APPEND _f " -isystem /usr/include/c++/14 -isystem /usr/include/x86_64-linux-gnu/c++/14")
string(APPEND _f " -isystem /usr/include/x86_64-linux-gnu -isystem /usr/include")
set(CMAKE_CXX_FLAGS_INIT "${_f}")
# As for the other targets of 32 bits: the system pages would be one region that does not grow
# (decision 0113 item 6). A module that takes no memory from them has none.
add_compile_definitions(VTR_ALLOC_CPU_CHUNK_BYTES=16384 VTR_ALLOC_PAGE_CHUNK_BYTES=0)
