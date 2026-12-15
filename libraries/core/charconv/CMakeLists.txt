cmake_minimum_required(VERSION 3.28)
project(vtr-charconv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The integer conversions are templates in the headers; each double conversion is an
# object of its own, so a program links only the ones it calls.
vtr_library(NAME charconv KIND portable DEPS core
  SOURCES src/decimal.cpp src/to_double.cpp src/format_double.cpp src/format_fixed.cpp)
vtr_test(NAME charconv_test SOURCES tests/charconv_test.cpp DEPS charconv)
vtr_test(NAME charconv_format_test SOURCES tests/charconv_format_test.cpp DEPS charconv)
vtr_fuzz(NAME charconv_fuzz SOURCES fuzz/charconv_fuzz.cpp DEPS charconv
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME charconv_bench SOURCES benchmarks/charconv_bench.cpp DEPS charconv)
vtr_example(NAME charconv_example SOURCES examples/integer_only.cpp DEPS charconv RUN
  FOOTPRINT charconv)
# The integer conversions link no floating-point code: an integer-only program holds none
# of the double conversions' symbols. Its integers are written by the one shared writer,
# not inlined at each call.
if(TARGET charconv_example AND VTR_BUILD_TESTS)
  add_test(NAME charconv_integer_only_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:charconv_example>
    --forbid "charconv::to_double" --forbid "charconv::format_double"
    --forbid "charconv::format_fixed" --forbid "charconv::detail::decimal"
    --require "charconv::detail::format_decimal")
  set_tests_properties(charconv_integer_only_footprint PROPERTIES
    LABELS "footprint;build-target:charconv_example" TIMEOUT 60)
endif()
