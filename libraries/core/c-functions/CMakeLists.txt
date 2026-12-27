cmake_minimum_required(VERSION 3.28)
project(vtr-c-functions VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The loop in memcpy must not become a call of memcpy. Clang needs the first flag for that and GCC
# the second as well. The test and the benchmark have them too, or they would look at the C
# library's functions.
set(loops_stay -fno-builtin)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  list(APPEND loops_stay -fno-tree-loop-distribute-patterns)
endif()
set_source_files_properties(src/functions.cpp tests/c_functions_test.cpp
  benchmarks/c_functions_bench.cpp PROPERTIES COMPILE_OPTIONS "${loops_stay}")

# The names of the C library are defined on a machine without an operating system only: a hosted
# program has them, and the sanitizers' own must not be replaced.
if(VTR_FREESTANDING)
  vtr_library(NAME c-functions KIND portable DEPS core SOURCES src/functions.cpp src/terminate.cpp)
  if(VTR_BUILD_TESTS)
    add_test(NAME c_functions_no_calls COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/no_calls.py $<TARGET_FILE:vtr_c_functions>)
    set_tests_properties(c_functions_no_calls PROPERTIES
      LABELS "build-target:vtr_c_functions" TIMEOUT 60)
  endif()
else()
  vtr_library(NAME c-functions KIND portable HEADER_ONLY DEPS core)
endif()
vtr_test(NAME c_functions_test SOURCES tests/c_functions_test.cpp DEPS c-functions)
vtr_benchmark(NAME c_functions_bench SOURCES benchmarks/c_functions_bench.cpp DEPS c-functions)
# uefi's guide has a whole program with it, which platforms/x86_64-uefi's guides_uefi_qemu boots.
vtr_example(NAME c_functions_needed SOURCES examples/c_functions_needed.cpp DEPS c-functions
  BOARD x86_64)
vtr_example(NAME c_functions_on_pc SOURCES examples/c_functions_on_pc.cpp DEPS c-functions
  OUTPUT examples/c_functions_on_pc.out FOOTPRINT c-functions)
