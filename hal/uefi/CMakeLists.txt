cmake_minimum_required(VERSION 3.28)
project(vtr-uefi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME uefi KIND machine HEADER_ONLY DEPS core machine text-grid timebase)
vtr_test(NAME exit_boot_test SOURCES tests/exit_boot_test.cpp DEPS uefi)
vtr_test(NAME memory_map_test SOURCES tests/memory_map_test.cpp DEPS uefi)
vtr_test(NAME uefi_gop_test SOURCES tests/uefi_gop_test.cpp DEPS uefi)
vtr_test(NAME uefi_rtc_test SOURCES tests/uefi_rtc_test.cpp DEPS uefi)
vtr_fuzz(NAME memory_map_fuzz SOURCES fuzz/memory_map_fuzz.cpp DEPS uefi CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME uefi_gop_fuzz SOURCES fuzz/gop_fuzz.cpp DEPS uefi CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/gop_corpus)
vtr_fuzz(NAME uefi_rtc_fuzz SOURCES fuzz/rtc_fuzz.cpp DEPS uefi CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/rtc_corpus)
vtr_benchmark(NAME memory_map_bench SOURCES benchmarks/memory_map_bench.cpp DEPS uefi)
# Booted by platforms/x86_64-uefi's guides_uefi_qemu.
vtr_example(NAME uefi_first SOURCES examples/uefi_first.cpp examples/uefi_runtime.cpp
  DEPS uefi x86_64 BOARD x86_64)
set_source_files_properties(examples/uefi_runtime.cpp PROPERTIES COMPILE_OPTIONS -fno-builtin)
