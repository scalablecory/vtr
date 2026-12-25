cmake_minimum_required(VERSION 3.28)
project(vtr-time VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One source: the system's clock (system_clock.hpp), out of line because <chrono> and
# <thread> are heavy. An image has no such clock, and there the library is its headers.
if(VTR_FREESTANDING)
  vtr_library(NAME time KIND portable HEADER_ONLY DEPS core charconv)
else()
  vtr_library(NAME time KIND portable DEPS core charconv SOURCES src/system_clock.cpp)
endif()
vtr_test(NAME time_test SOURCES tests/time_test.cpp DEPS time)
vtr_test(NAME time_queue_test SOURCES tests/time_queue_test.cpp DEPS time)
vtr_test(NAME time_system_clock_test SOURCES tests/time_system_clock_test.cpp DEPS time)
# A literal that is no whole number of its unit, or is too long, does not compile
# (tests/time_literals_refused.cpp); case 0 compiles.
if(TARGET time_test AND NOT VTR_FREESTANDING)
  set(time_literals_flags ${CMAKE_CURRENT_BINARY_DIR}/time_literals_flags.rsp)
  set(time_literals_includes "$<TARGET_PROPERTY:time_test,INCLUDE_DIRECTORIES>")
  set(time_literals_definitions "$<TARGET_PROPERTY:time_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${time_literals_flags} CONTENT
    "-I$<JOIN:${time_literals_includes},\n-I>\n$<$<BOOL:${time_literals_definitions}>:-D$<JOIN:${time_literals_definitions},\n-D>>\n")
  set(time_literals_expect "compiles" "this_time_is_too_long" "operator\"\"_s")
  foreach(n 0 1 2)
    add_test(NAME time_literals_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${time_literals_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/time_literals_refused.cpp)
    set_tests_properties(time_literals_refused_${n} PROPERTIES TIMEOUT 60
      LABELS "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/time_literals_refused.cpp")
    if(NOT n EQUAL 0)
      list(GET time_literals_expect ${n} expect)
      set_tests_properties(time_literals_refused_${n} PROPERTIES PASS_REGULAR_EXPRESSION
        "${expect}")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME time_bench SOURCES benchmarks/time_bench.cpp DEPS time)
vtr_example(NAME time_example SOURCES examples/time_example.cpp DEPS time
  OUTPUT examples/time_example.out)
vtr_example(NAME time_kitchen SOURCES examples/time_kitchen.cpp DEPS time
  OUTPUT examples/time_kitchen.out FOOTPRINT time)
vtr_example(NAME time_blink SOURCES examples/time_blink.cpp DEPS time
  OUTPUT examples/time_blink.out)
vtr_example(NAME time_board SOURCES examples/time_board.cpp DEPS time
  OUTPUT examples/time_board.out)
vtr_example(NAME time_never SOURCES examples/time_never.cpp DEPS time
  OUTPUT examples/time_never.out)
vtr_example(NAME time_egg_test SOURCES examples/time_egg_test.cpp examples/egg_timer.hpp
  DEPS time OUTPUT examples/time_egg_test.out)
vtr_fuzz(NAME timer_heap_fuzz SOURCES fuzz/timer_heap_fuzz.cpp DEPS time
         CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
