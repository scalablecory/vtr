cmake_minimum_required(VERSION 3.28)
project(vtr-random-linux VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random-linux KIND hosted HEADER_ONLY DEPS random)
vtr_test(NAME random_linux_test SOURCES tests/random_linux_test.cpp DEPS random-linux)
# A dropped `fill` draws a warning: tests/random_linux_dropped.cpp.
if(TARGET random_linux_test AND VTR_COMPILE_TESTS)
  set(dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/random_linux_dropped.rsp)
  file(GENERATE OUTPUT ${dropped_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:random_linux_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n 0 1)
    add_test(NAME random_linux_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/random_linux_dropped.cpp)
    set_tests_properties(random_linux_dropped_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/random_linux_dropped.cpp")
  endforeach()
  set_tests_properties(random_linux_dropped_1 PROPERTIES PASS_REGULAR_EXPRESSION "nodiscard")
endif()
vtr_example(NAME getrandom_example SOURCES examples/getrandom_example.cpp DEPS random-linux
  OUTPUT examples/getrandom_example.out FOOTPRINT random-linux)
vtr_benchmark(NAME getrandom_bench SOURCES benchmarks/getrandom_bench.cpp DEPS random-linux)
