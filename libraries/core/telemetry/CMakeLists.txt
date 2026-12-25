cmake_minimum_required(VERSION 3.28)
project(vtr-telemetry VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME telemetry KIND portable HEADER_ONLY DEPS core)
vtr_example(NAME telemetry_example SOURCES examples/telemetry_example.cpp DEPS telemetry
  OUTPUT examples/telemetry_example.out FOOTPRINT telemetry)
vtr_example(NAME telemetry_cinema SOURCES examples/telemetry_cinema.cpp examples/cinema.hpp
  DEPS telemetry OUTPUT examples/telemetry_cinema.out)
vtr_example(NAME telemetry_doors SOURCES examples/telemetry_doors.cpp DEPS telemetry
  OUTPUT examples/telemetry_doors.out)
vtr_example(NAME telemetry_live SOURCES examples/telemetry_live.cpp DEPS telemetry
  OUTPUT examples/telemetry_live.out)
vtr_example(NAME telemetry_names SOURCES examples/telemetry_names.cpp DEPS telemetry
  OUTPUT examples/telemetry_names.out)
vtr_example(NAME telemetry_cinema_test SOURCES examples/telemetry_cinema_test.cpp
  DEPS telemetry OUTPUT examples/telemetry_cinema_test.out)
vtr_test(NAME telemetry_test SOURCES tests/telemetry_test.cpp DEPS telemetry)
if(TARGET telemetry_test AND NOT VTR_FREESTANDING)
  # What does not compile, or warns: tests/telemetry_refused.cpp. The texts are GCC's and
  # Clang's words for a number that is not constant, a deleted function (twice), the
  # header's own text and a dropped answer.
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/telemetry_refused.rsp)
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:telemetry_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  set(n 0)
  foreach(expect IN ITEMS "" "constant expression" "deleted" "never below zero" "deleted"
      "nodiscard" "constant expression" "deleted" "a source has a member" "nodiscard")
    add_test(NAME telemetry_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/telemetry_refused.cpp)
    set_tests_properties(telemetry_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:libraries/core/telemetry/tests/telemetry_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(telemetry_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${expect}")
    endif()
    math(EXPR n "${n} + 1")
  endforeach()
endif()
vtr_benchmark(NAME telemetry_bench SOURCES benchmarks/telemetry_bench.cpp DEPS telemetry)
