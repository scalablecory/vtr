cmake_minimum_required(VERSION 3.28)
project(vtr-random-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random-windows KIND hosted DEPS random SOURCES src/bcrypt.cpp)
target_link_libraries(vtr_random_windows PUBLIC bcrypt)
vtr_test(NAME random_windows_test SOURCES tests/random_windows_test.cpp DEPS random-windows)
# A dropped `fill` draws a warning: tests/random_windows_dropped.cpp.
if(TARGET random_windows_test)
  set(dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/random_windows_dropped.rsp)
  file(GENERATE OUTPUT ${dropped_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:random_windows_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n 0 1)
    add_test(NAME random_windows_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/random_windows_dropped.cpp)
    set_tests_properties(random_windows_dropped_${n} PROPERTIES TIMEOUT 60 LABELS build-nothing)
  endforeach()
  set_tests_properties(random_windows_dropped_1 PROPERTIES PASS_REGULAR_EXPRESSION "nodiscard")
endif()
vtr_benchmark(NAME bcrypt_bench SOURCES benchmarks/bcrypt_bench.cpp DEPS random-windows)
vtr_example(NAME bcrypt_example SOURCES examples/bcrypt_example.cpp DEPS random-windows
  OUTPUT examples/bcrypt_example.out)
