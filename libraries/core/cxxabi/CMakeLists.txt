cmake_minimum_required(VERSION 3.28)
project(vtr-cxxabi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The C++ language runtime of the no-OS images (decision 0096 item 2): the personality
# routine and LSDA parser, the __cxa_* layer, the per-core exception pool and caught
# stack, and the standard exception and type-info classes catch matching needs. The
# parser, the personality's decision and the per-core state are portable and tested on
# any host; a no-OS build (x86-64, AArch64, RV32, and 32-bit Arm with the EHABI) also
# compiles the ABI entry points over the image's tables. A hosted build keeps the toolchain's runtime
# (libsupc++), whose names the entry points are.
set(cxxabi_sources src/runtime.cpp)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64|riscv32|arm)$")
  list(APPEND cxxabi_sources src/abi.cpp src/personality.cpp src/except_table.cpp
       src/std_exceptions.cpp src/type_info.cpp src/class_walk.cpp src/pointer_type_info.cpp
       src/bad_cast.cpp)
  # The standard and type-info classes' vtables point at their type-infos, emitted only
  # with RTTI (type_info.cpp also emits the fundamental type-infos); bad_cast.cpp throws.
  set_source_files_properties(src/type_info.cpp src/class_walk.cpp src/pointer_type_info.cpp
    PROPERTIES COMPILE_OPTIONS -frtti)
  set_source_files_properties(src/bad_cast.cpp PROPERTIES
    COMPILE_OPTIONS "-fexceptions;-frtti")
  if(CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
    # 32-bit Arm (the EHABI) ends a cleanup through __cxa_end_cleanup. The files whose
    # noreturn functions an exception leaves through (__cxa_throw, __cxa_rethrow,
    # std::rethrow_exception, __cxa_end_cleanup) are built with exceptions, so GCC's Arm
    # backend keeps their callee-saved saves (vtr/unwind/abi.hpp says why).
    list(APPEND cxxabi_sources src/end_cleanup.cpp)
    set_source_files_properties(src/abi.cpp src/end_cleanup.cpp PROPERTIES
      COMPILE_OPTIONS -fexceptions)
    set_source_files_properties(src/std_exceptions.cpp PROPERTIES
      COMPILE_OPTIONS "-fexceptions;-frtti")
  else()
    set_source_files_properties(src/std_exceptions.cpp PROPERTIES COMPILE_OPTIONS -frtti)
  endif()
endif()
vtr_library(NAME cxxabi KIND portable DEPS core unwind SOURCES ${cxxabi_sources})
vtr_test(NAME cxxabi_runtime_test SOURCES tests/cxxabi_runtime_test.cpp DEPS cxxabi)
vtr_test(NAME cxxabi_lsda_test SOURCES tests/cxxabi_lsda_test.cpp DEPS cxxabi)
vtr_test(NAME cxxabi_personality_test SOURCES tests/cxxabi_personality_test.cpp DEPS cxxabi)
# The RTTI case table on the host's runtime: the source of rtti_expected.hpp's answers.
vtr_test(NAME cxxabi_rtti_test SOURCES tests/cxxabi_rtti_test.cpp DEPS cxxabi)
set_source_files_properties(tests/cxxabi_rtti_test.cpp PROPERTIES
  COMPILE_OPTIONS "-fexceptions;-frtti")
vtr_fuzz(NAME cxxabi_lsda_fuzz SOURCES fuzz/lsda_fuzz.cpp DEPS cxxabi
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME cxxabi_bench SOURCES benchmarks/cxxabi_bench.cpp DEPS cxxabi)
vtr_example(NAME cxxabi_example SOURCES examples/cxxabi_example.cpp DEPS cxxabi RUN
  FOOTPRINT cxxabi)
