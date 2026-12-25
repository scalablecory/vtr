cmake_minimum_required(VERSION 3.28)
project(vtr-wide VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME wide KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME wide_test SOURCES tests/wide_test.cpp DEPS wide)
vtr_test(NAME wide32_test SOURCES tests/wide32_test.cpp DEPS wide)
vtr_test(NAME wide_gnu_test SOURCES tests/wide_gnu_test.cpp DEPS wide)
if(TARGET wide_gnu_test)
  set_target_properties(wide_gnu_test PROPERTIES CXX_EXTENSIONS ON)
endif()
# A signed variable, a negative constant and a double are no unsigned number; case 0 compiles.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(wide_refused_expect "compiles" "constant expression" "panic" "no match|invalid operands")
  foreach(n 0 1 2 3)
    add_test(NAME wide_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${VTR_ROOT}/libraries/core/core/include ${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_refused.cpp)
    set_tests_properties(wide_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/wide_refused.cpp")
    list(GET wide_refused_expect ${n} expect)
    if(NOT expect STREQUAL "compiles")
      set_tests_properties(wide_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME wide_bench SOURCES benchmarks/wide_bench.cpp DEPS wide)
vtr_example(NAME wide_first SOURCES examples/wide_first.cpp DEPS wide
  OUTPUT examples/wide_first.out FOOTPRINT wide)
vtr_example(NAME wide_spread SOURCES examples/wide_spread.cpp DEPS wide
  OUTPUT examples/wide_spread.out)
vtr_example(NAME wide_limit SOURCES examples/wide_limit.cpp DEPS wide wide-text
  OUTPUT examples/wide_limit.out)
