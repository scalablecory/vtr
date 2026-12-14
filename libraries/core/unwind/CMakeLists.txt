cmake_minimum_required(VERSION 3.28)
project(vtr-unwind VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The DWARF and Arm EHABI unwinders (decision 0096 item 2). The parsers, the row and
# instruction interpreters, the table searches and the engines are header-only templates,
# tested on any host for every architecture. A no-OS build of a DWARF target (x86-64,
# AArch64, RV32) also
# compiles the level I ABI over the image's own tables, whose register save and restore
# the architecture's hal/ component supplies.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|aarch64|riscv32)$")
  vtr_library(NAME unwind KIND portable SOURCES src/abi.cpp src/image_tables.cpp)
elseif(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  # 32-bit Arm unwinds by the EHABI's index tables (ehabi.hpp); the save and restore are
  # hal/cortex_m's.
  vtr_library(NAME unwind KIND portable SOURCES src/ehabi_abi.cpp src/image_tables.cpp)
  # With exceptions: GCC's Arm backend keeps the callee-saved saves of a noreturn
  # function only when it may throw (_Unwind_Resume; abi.hpp says why).
  set_source_files_properties(src/ehabi_abi.cpp PROPERTIES COMPILE_OPTIONS -fexceptions)
else()
  vtr_library(NAME unwind KIND portable HEADER_ONLY)
endif()
vtr_test(NAME unwind_cfi_test SOURCES tests/unwind_cfi_test.cpp DEPS unwind)
vtr_test(NAME unwind_rows_test SOURCES tests/unwind_rows_test.cpp DEPS unwind)
vtr_test(NAME unwind_expression_test SOURCES tests/unwind_expression_test.cpp DEPS unwind)
vtr_test(NAME unwind_walk_test SOURCES tests/unwind_walk_test.cpp DEPS unwind)
vtr_test(NAME unwind_raise_test SOURCES tests/unwind_raise_test.cpp DEPS unwind)
vtr_test(NAME unwind_ehabi_table_test SOURCES tests/unwind_ehabi_table_test.cpp DEPS unwind)
vtr_test(NAME unwind_ehabi_raise_test SOURCES tests/unwind_ehabi_raise_test.cpp DEPS unwind)
vtr_fuzz(NAME unwind_cfi_fuzz SOURCES fuzz/cfi_fuzz.cpp DEPS unwind
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME unwind_ehabi_fuzz SOURCES fuzz/ehabi_fuzz.cpp DEPS unwind
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/ehabi_corpus)
vtr_benchmark(NAME unwind_bench SOURCES benchmarks/unwind_bench.cpp DEPS unwind)
vtr_example(NAME unwind_example SOURCES examples/unwind_example.cpp DEPS unwind RUN
  FOOTPRINT unwind)
