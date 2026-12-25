cmake_minimum_required(VERSION 3.28)
project(vtr-fmath VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME fmath KIND portable HEADER_ONLY DEPS core wide)
# The full accuracy sweep is slow in unoptimized standalone builds on shared
# hosts (113 s at load 49, and a 120 s dependency-test timeout). Keep every case
# and accuracy threshold; give this bounded numerical sweep its own budget.
vtr_test(NAME fmath_test SOURCES tests/fmath_test.cpp DEPS fmath TIMEOUT 600)
vtr_test(NAME fmath_sqrt_test SOURCES tests/fmath_sqrt_test.cpp DEPS fmath)
vtr_test(NAME fmath_angles_test SOURCES tests/fmath_angles_test.cpp DEPS fmath)
vtr_test(NAME fmath_single_test SOURCES tests/fmath_single_test.cpp DEPS fmath)
vtr_test(NAME fmath_statistics_test SOURCES tests/fmath_statistics_test.cpp DEPS fmath)
# Where the compiler may join a multiplication and an addition, whoever forgets
# -ffp-contract=off gets other last digits. The accuracy has to hold there as well.
if(CMAKE_CXX_FLAGS MATCHES "x86-64-v3" OR CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  vtr_test(NAME fmath_contracted_test SOURCES tests/fmath_contracted_test.cpp DEPS fmath
    TIMEOUT 600)
  if(TARGET fmath_contracted_test)
    set_source_files_properties(tests/fmath_contracted_test.cpp PROPERTIES
      COMPILE_OPTIONS "-ffp-contract=fast;-DVTR_FMATH_CONTRACTED")
  endif()
elseif(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND NOT WIN32)
  # Never built: it puts the file in the compile database, where clang-tidy reads its flags.
  add_library(fmath_contracted_flags OBJECT EXCLUDE_FROM_ALL tests/fmath_contracted_test.cpp)
  target_link_libraries(fmath_contracted_flags PRIVATE vtr::fmath vtr_testing)
endif()
# Compares every float there is, in 1.5 hours of processor time: a program to run by hand
# after a change to detail/single_impl.hpp, not a test.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND NOT WIN32)
  add_executable(fmath_single_all EXCLUDE_FROM_ALL tests/fmath_single_all.cpp)
  target_link_libraries(fmath_single_all PRIVATE vtr::fmath)
endif()
vtr_benchmark(NAME fmath_bench SOURCES benchmarks/fmath_bench.cpp DEPS fmath)
vtr_example(NAME fmath_first SOURCES examples/fmath_first.cpp DEPS fmath
  OUTPUT examples/fmath_first.out)
vtr_example(NAME fmath_dice SOURCES examples/fmath_dice.cpp DEPS fmath
  OUTPUT examples/fmath_dice.out FOOTPRINT fmath)
vtr_example(NAME fmath_kicks SOURCES examples/fmath_kicks.cpp DEPS fmath
  OUTPUT examples/fmath_kicks.out)
vtr_example(NAME fmath_tilt SOURCES examples/fmath_tilt.cpp DEPS fmath
  OUTPUT examples/fmath_tilt.out)
vtr_example(NAME fmath_poll SOURCES examples/fmath_poll.cpp DEPS fmath
  OUTPUT examples/fmath_poll.out)
