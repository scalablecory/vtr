cmake_minimum_required(VERSION 3.28)
project(vtr-acpi VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME acpi KIND portable HEADER_ONLY)
vtr_test(NAME acpi_test SOURCES tests/acpi_test.cpp tests/acpi_questions_test.cpp DEPS acpi)
# The memory of QEMU's q35 where its firmware left the tables: the RSDP, then the tables.
set(q35 f5290 ${CMAKE_CURRENT_SOURCE_DIR}/examples/q35-rsdp.bin
  ffe23b4 ${CMAKE_CURRENT_SOURCE_DIR}/examples/q35-tables.bin)
vtr_example(NAME acpi_machine SOURCES examples/acpi_machine.cpp DEPS acpi core
  OUTPUT examples/acpi_machine.out ARGS ${q35} FOOTPRINT acpi)
vtr_example(NAME acpi_processors SOURCES examples/acpi_processors.cpp DEPS acpi core
  OUTPUT examples/acpi_processors.out ARGS ${q35})
vtr_example(NAME acpi_image SOURCES examples/acpi_image.cpp DEPS acpi BOARD x86_64)
vtr_benchmark(NAME acpi_bench SOURCES benchmarks/acpi_bench.cpp DEPS acpi)
vtr_fuzz(NAME acpi_tables_fuzz SOURCES fuzz/tables_fuzz.cpp DEPS acpi CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
