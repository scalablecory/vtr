cmake_minimum_required(VERSION 3.28)
project(vtr-json VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The pointer formatter is an object of its own, so a program links it only if it calls
# it (the reader and writer are templates in the headers; numbers convert in `charconv`).
vtr_library(NAME json KIND portable DEPS core charconv SOURCES src/pointer.cpp)
vtr_test(NAME json_number_test SOURCES tests/json_number_test.cpp DEPS json)
vtr_test(NAME json_reader_test SOURCES tests/json_reader_test.cpp DEPS json)
vtr_test(NAME json_conformance_test SOURCES tests/json_conformance_test.cpp DEPS json)
vtr_test(NAME json_writer_test SOURCES tests/json_writer_test.cpp DEPS json)
vtr_test(NAME json_fields_test SOURCES tests/json_fields_test.cpp DEPS json)
vtr_test(NAME json_gnu_test SOURCES tests/json_gnu_test.cpp DEPS json)
if(TARGET json_gnu_test)
  set_target_properties(json_gnu_test PROPERTIES CXX_EXTENSIONS ON)
endif()
vtr_test(NAME json_fuzz_check_test SOURCES tests/json_fuzz_check_test.cpp DEPS json)
vtr_fuzz(NAME json_read_fuzz SOURCES fuzz/read_fuzz.cpp DEPS json
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/read_corpus)
vtr_benchmark(NAME json_bench SOURCES benchmarks/json_bench.cpp DEPS json)
vtr_example(NAME json_first SOURCES examples/json_first.cpp DEPS json arena
  OUTPUT examples/json_first.out)
vtr_example(NAME json_where SOURCES examples/json_where.cpp DEPS json arena
  OUTPUT examples/json_where.out)
vtr_example(NAME json_forecast SOURCES examples/json_forecast.cpp DEPS json arena
  OUTPUT examples/json_forecast.out)
vtr_example(NAME json_write SOURCES examples/json_write.cpp DEPS json
  OUTPUT examples/json_write.out FOOTPRINT json)
# A description with a name the writer cannot write as is, a name twice, or one member
# under two names does not compile (decision 0110 item 2); cases 0 and 3 (no members) do.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  set(json_fields_refused_expect "compiles" "printable ASCII" "two members with one name"
    "compiles" "one member under two names")
  foreach(n 0 1 2 3 4)
    add_test(NAME json_fields_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${VTR_ROOT}/libraries/formats/json/include
      -I${VTR_ROOT}/libraries/core/core/include -I${VTR_ROOT}/libraries/core/charconv/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/json_fields_refused.cpp)
    set_property(TEST json_fields_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/json_fields_refused.cpp")
    set_tests_properties(json_fields_refused_${n} PROPERTIES
      TIMEOUT 60)
    set_property(TEST json_fields_refused_${n} APPEND PROPERTY LABELS "build-target:json_fields_test")
    list(GET json_fields_refused_expect ${n} expect)
    if(NOT expect STREQUAL "compiles")
      set_tests_properties(json_fields_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
    endif()
  endforeach()
endif()
