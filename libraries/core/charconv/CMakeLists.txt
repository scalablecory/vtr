cmake_minimum_required(VERSION 3.28)
project(vtr-charconv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The integer conversions are templates in the headers; each double conversion is an
# object of its own, so a program links only the ones it calls.
vtr_library(NAME charconv KIND portable DEPS core
  SOURCES src/decimal.cpp src/powers.cpp src/shortest_digits.cpp src/nearest_bits.cpp
  src/number_text.cpp src/exact_bits.cpp src/shortest_text.cpp
  src/to_double.cpp src/to_float.cpp src/format_double.cpp src/format_float.cpp
  src/format_fixed.cpp src/fixed.cpp src/shortest.cpp src/shortest_float.cpp)
vtr_test(NAME charconv_test SOURCES tests/charconv_test.cpp DEPS charconv)
vtr_test(NAME charconv_format_test SOURCES tests/charconv_format_test.cpp DEPS charconv)
vtr_test(NAME charconv_text_test SOURCES tests/charconv_text_test.cpp DEPS charconv)
vtr_test(NAME charconv_float_test SOURCES tests/charconv_float_test.cpp DEPS charconv)
vtr_test(NAME charconv_hex_test SOURCES tests/charconv_hex_test.cpp DEPS charconv)
vtr_test(NAME charconv_fuzz_check_test SOURCES tests/charconv_fuzz_check_test.cpp DEPS charconv)
vtr_fuzz(NAME charconv_fuzz SOURCES fuzz/charconv_fuzz.cpp DEPS charconv
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME charconv_bench SOURCES benchmarks/charconv_bench.cpp DEPS charconv
  COUNTS benchmarks/counts.json)
vtr_example(NAME charconv_first SOURCES examples/charconv_first.cpp DEPS charconv
  OUTPUT examples/charconv_first.out DRIVER examples/charconv_first.py)
vtr_example(NAME charconv_same_number SOURCES examples/charconv_same_number.cpp DEPS charconv
  OUTPUT examples/charconv_same_number.out)
vtr_example(NAME charconv_requests SOURCES examples/charconv_requests.cpp DEPS charconv
  OUTPUT examples/charconv_requests.out)
vtr_example(NAME charconv_settings SOURCES examples/charconv_settings.cpp DEPS charconv
  OUTPUT examples/charconv_settings.out FOOTPRINT charconv)
# The integer conversions link no floating-point code: an integer-only program holds none
# of the double conversions' symbols. Its integers are written by the one shared writer,
# not inlined at each call.
if(TARGET charconv_settings AND VTR_BUILD_TESTS)
  add_test(NAME charconv_integer_only_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:charconv_settings>
    --forbid "charconv::to_double" --forbid "charconv::format_double"
    --forbid "charconv::format_fixed" --forbid "charconv::detail::decimal"
    --forbid "charconv::detail::power_of_ten" --forbid "charconv::detail::nearest_bits"
    --forbid "charconv::detail::shortest_text" --forbid "charconv::detail::write_"
    --require "charconv::detail::format_decimal")
  set_tests_properties(charconv_integer_only_footprint PROPERTIES
    LABELS "footprint;build-target:charconv_settings" TIMEOUT 60)
endif()
# The doubles against exact rational arithmetic (tools/reference/exact_double.py), not
# glibc or libstdc++: tests/exact_oracle.py feeds the probe its cases and checks each.
vtr_example(NAME charconv_exact_probe SOURCES tests/charconv_exact_probe.cpp DEPS charconv)
if(TARGET charconv_exact_probe AND VTR_BUILD_TESTS)
  add_test(NAME charconv_exact_oracle COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/exact_oracle.py ${CMAKE_CROSSCOMPILING_EMULATOR}
    $<TARGET_FILE:charconv_exact_probe>)
  set_tests_properties(charconv_exact_oracle PROPERTIES
    LABELS "build-target:charconv_exact_probe" TIMEOUT 60)
endif()
