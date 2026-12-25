cmake_minimum_required(VERSION 3.28)
project(vtr-cxxabi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The C++ language runtime of the no-OS images (decision 0096 item 2): the personality
# routine and LSDA parser, the __cxa_* layer, the per-core exceptions, and the standard
# exception and type-info classes catch matching needs. The parser, the personality's
# decision and the per-core state are portable and tested on any host; a no-OS build
# (x86-64, AArch64, RV32, and 32-bit Arm with the EHABI) also compiles the ABI entry
# points over the image's tables. A hosted build keeps the toolchain's runtime
# (libsupc++), whose names the entry points are.
set(cxxabi_sources src/runtime.cpp src/memory.cpp src/uncaught.cpp)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64|riscv32|arm)$")
  list(APPEND cxxabi_sources src/abi.cpp src/throw.cpp src/exception_slot.cpp src/personality.cpp
       src/except_table.cpp src/std_exceptions.cpp src/type_info.cpp src/class_walk.cpp src/pointer_type_info.cpp
       src/bad_cast.cpp src/nested.cpp src/stdexcept.cpp)
  if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    # 32-bit Arm (the EHABI) ends a cleanup through __cxa_end_cleanup.
    list(APPEND cxxabi_sources src/end_cleanup.cpp)
  endif()
endif()
vtr_library(NAME cxxabi KIND portable DEPS core unwind SOURCES ${cxxabi_sources})
vtr_test(NAME cxxabi_runtime_test SOURCES tests/cxxabi_runtime_test.cpp DEPS cxxabi)
vtr_test(NAME cxxabi_lsda_test SOURCES tests/cxxabi_lsda_test.cpp DEPS cxxabi)
vtr_test(NAME cxxabi_personality_test SOURCES tests/cxxabi_personality_test.cpp DEPS cxxabi)
# The RTTI case table on the host's runtime: the source of rtti_expected.hpp's answers.
vtr_test(NAME cxxabi_rtti_test SOURCES tests/cxxabi_rtti_test.cpp DEPS cxxabi)
vtr_fuzz(NAME cxxabi_lsda_fuzz SOURCES fuzz/lsda_fuzz.cpp DEPS cxxabi
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME cxxabi_bench SOURCES benchmarks/cxxabi_bench.cpp DEPS cxxabi)
vtr_example(NAME cxxabi_example SOURCES examples/cxxabi_example.cpp DEPS cxxabi
  OUTPUT examples/cxxabi_example.out FOOTPRINT cxxabi)
# What an image may write: guides_qemu (platforms/x86_64-uefi) boots it.
vtr_example(NAME cxxabi_image SOURCES examples/cxxabi_image.cpp DEPS cxxabi BOARD x86_64)
