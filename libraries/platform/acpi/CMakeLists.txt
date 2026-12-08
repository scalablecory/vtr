cmake_minimum_required(VERSION 3.28)
project(vtr-acpi VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME acpi KIND portable HEADER_ONLY)
vtr_test(NAME acpi_test SOURCES tests/acpi_test.cpp DEPS acpi)
vtr_example(NAME acpi_example SOURCES examples/acpi_example.cpp DEPS acpi RUN FOOTPRINT acpi)
vtr_benchmark(NAME acpi_bench SOURCES benchmarks/acpi_bench.cpp DEPS acpi)
vtr_fuzz(NAME acpi_tables_fuzz SOURCES fuzz/tables_fuzz.cpp DEPS acpi CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
