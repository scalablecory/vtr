cmake_minimum_required(VERSION 3.28)
project(vtr-random VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME random KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME random_test SOURCES tests/random_test.cpp DEPS random)
# A dropped `fill` draws a warning: tests/random_dropped.cpp.
if(TARGET random_test AND VTR_COMPILE_TESTS)
  set(dropped_flags ${CMAKE_CURRENT_BINARY_DIR}/random_dropped.rsp)
  file(GENERATE OUTPUT ${dropped_flags} CONTENT
    "-I$<JOIN:$<TARGET_PROPERTY:random_test,INCLUDE_DIRECTORIES>,\n-I>\n")
  foreach(n 0 1 2)
    add_test(NAME random_dropped_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/random_dropped.cpp)
    set_tests_properties(random_dropped_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/random_dropped.cpp")
  endforeach()
  set_tests_properties(random_dropped_1 random_dropped_2 PROPERTIES
    PASS_REGULAR_EXPRESSION "nodiscard")
  # A predictable source where a key is made does not compile: tests/random_predictable.cpp.
  foreach(n 0 1)
    add_test(NAME random_predictable_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -Werror -DVTR_CASE=${n} @${dropped_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/random_predictable.cpp)
    set_tests_properties(random_predictable_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/random_predictable.cpp")
  endforeach()
  set_tests_properties(random_predictable_1 PROPERTIES
    PASS_REGULAR_EXPRESSION "same bytes again after a restart")
endif()
vtr_benchmark(NAME random_bench SOURCES benchmarks/random_bench.cpp DEPS random)
vtr_example(NAME random_example SOURCES examples/random_example.cpp DEPS random
  OUTPUT examples/random_example.out FOOTPRINT random)
# Windows' standard library shuffles in another way, so there these two only have to run.
set(cards_run OUTPUT examples/random_cards.out)
set(cards_test_run OUTPUT examples/random_cards_test.out)
if(WIN32)
  set(cards_run RUN)
  set(cards_test_run RUN)
endif()
vtr_example(NAME random_cards SOURCES examples/random_cards.cpp examples/cards.hpp
  DEPS random ${cards_run})
vtr_example(NAME random_cloakroom SOURCES examples/random_cloakroom.cpp DEPS random
  OUTPUT examples/random_cloakroom.out)
vtr_example(NAME random_no_chance SOURCES examples/random_no_chance.cpp DEPS random
  OUTPUT examples/random_no_chance.out)
vtr_example(NAME random_cards_test SOURCES examples/random_cards_test.cpp DEPS random
  ${cards_test_run})
