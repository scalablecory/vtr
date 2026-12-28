cmake_minimum_required(VERSION 3.28)
project(vtr-passwords VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME passwords KIND portable HEADER_ONLY
  DEPS core coro time random allocators async-io executor sync crypto)
vtr_test(NAME passwords_keeper_test SOURCES tests/passwords_keeper_test.cpp
  DEPS passwords simulation)
# Includes examples/club_door.cpp, the guide's program.
vtr_test(NAME passwords_club_test SOURCES tests/passwords_club_test.cpp
  DEPS passwords net-system)
# Its page source is one that refuses, so it is a program of its own.
vtr_test(NAME passwords_memory_test SOURCES tests/passwords_memory_test.cpp
  DEPS passwords simulation)
if(TARGET passwords_memory_test)
  set_target_properties(passwords_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(passwords_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# What would let a wrong password in does not compile: tests/passwords_refused.cpp, whose case 0
# must. The include directories and definitions are passwords_keeper_test's, in a response file.
if(TARGET passwords_keeper_test AND VTR_COMPILE_TESTS)
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/passwords_refused.rsp)
  set(refused_includes "$<TARGET_PROPERTY:passwords_keeper_test,INCLUDE_DIRECTORIES>")
  set(refused_definitions "$<TARGET_PROPERTY:passwords_keeper_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:${refused_includes},\n-I>\n$<$<BOOL:${refused_definitions}>:-D$<JOIN:${refused_definitions},\n-D>>\n")
  foreach(n RANGE 10)
    add_test(NAME passwords_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/passwords_refused.cpp)
    set_tests_properties(passwords_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/passwords_refused.cpp")
    if(n GREATER 6)
      set_tests_properties(passwords_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "conversion from .*_answer.* to .*std::(optional|expected)<.*ambiguous")
    elseif(n GREATER 0)
      set_tests_properties(passwords_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a check of a password is not raced")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME passwords_bench SOURCES benchmarks/passwords_bench.cpp
  DEPS passwords random-system)
vtr_example(NAME club_door SOURCES examples/club_door.cpp DEPS passwords net-system
  OUTPUT examples/club_door.out FOOTPRINT passwords)
vtr_example(NAME club_rush SOURCES examples/club_rush.cpp DEPS passwords net-system
  OUTPUT examples/club_rush.out)
