cmake_minimum_required(VERSION 3.28)
project(vtr-acpi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME acpi KIND portable HEADER_ONLY)
vtr_test(NAME acpi_test SOURCES tests/acpi_test.cpp DEPS acpi)
