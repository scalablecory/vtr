cmake_minimum_required(VERSION 3.28)
project(vtr-parse VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The kernel helpers and the seam iterator are templates in the headers; the kernels are
# their protocols' (http's request head).
vtr_library(NAME parse KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME parse_seam_test SOURCES tests/parse_seam_test.cpp DEPS parse)
vtr_test(NAME parse_cuts_test SOURCES tests/parse_cuts_test.cpp DEPS parse)
vtr_test(NAME parse_feeder_test SOURCES tests/parse_feeder_test.cpp DEPS parse)
vtr_test(NAME parse_step_test SOURCES tests/parse_step_test.cpp DEPS parse)
vtr_fuzz(NAME parse_seam_fuzz SOURCES fuzz/seam_fuzz.cpp DEPS parse
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME parse_bench SOURCES benchmarks/parse_bench.cpp DEPS parse)
vtr_example(NAME parse_check SOURCES examples/parse_check.cpp DEPS parse
  OUTPUT examples/parse_check.out)
vtr_example(NAME parse_settings SOURCES examples/parse_settings.cpp DEPS parse
  OUTPUT examples/parse_settings.out)
if(NOT WIN32) # read(2)
  vtr_example(NAME parse_first SOURCES examples/parse_first.cpp examples/mail_text.hpp DEPS parse
    OUTPUT examples/parse_first.out DRIVER examples/parse_first.py FOOTPRINT parse)
  vtr_example(NAME parse_stream SOURCES examples/parse_stream.cpp DEPS parse
    OUTPUT examples/parse_stream.out DRIVER examples/parse_stream.py)
endif()
# A parser that does not say whether the input may end (case 1), or has another mistake in
# its declarations, does not compile, and is told why; case 0 does.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(parse_step_refused_expect "compiles" "may the input end here" "`decision step"
    "one byte at least" "without a number")
  foreach(n 0 1 2 3 4)
    add_test(NAME parse_step_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${VTR_ROOT}/libraries/core/core/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/parse_step_refused.cpp)
    set_property(TEST parse_step_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/parse_step_refused.cpp"
      "build-nothing")
    set_tests_properties(parse_step_refused_${n} PROPERTIES TIMEOUT 60)
    list(GET parse_step_refused_expect ${n} expect)
    if(NOT expect STREQUAL "compiles")
      set_tests_properties(parse_step_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
