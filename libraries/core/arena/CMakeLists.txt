cmake_minimum_required(VERSION 3.28)
project(vtr-arena VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME arena KIND portable DEPS core allocators buffer pools SOURCES src/arena.cpp)
vtr_test(NAME arena_test SOURCES tests/arena_test.cpp DEPS arena)
vtr_test(NAME arena_from_test SOURCES tests/arena_from_test.cpp DEPS arena)
vtr_test(NAME arena_vector_test SOURCES tests/arena_vector_test.cpp DEPS arena)
vtr_test(NAME arena_allocator_test SOURCES tests/arena_allocator_test.cpp DEPS arena)
vtr_test(NAME arena_late_test SOURCES tests/arena_late_test.cpp DEPS arena)
# make<T>, make_array<T> and arena_vector<T> of a type with a destructor must not compile,
# failing with their own diagnostic (tests/arena_make_refused.cpp; case 0, a trivially
# destructible type, must compile). The include directories and definitions are the test's,
# in a response file.
if(TARGET arena_test AND VTR_COMPILE_TESTS)
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/arena_make_refused_flags.rsp)
  set(refused_includes "$<TARGET_PROPERTY:arena_test,INCLUDE_DIRECTORIES>")
  set(refused_definitions "$<TARGET_PROPERTY:arena_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${refused_flags} CONTENT
    "-I$<JOIN:${refused_includes},\n-I>\n$<$<BOOL:${refused_definitions}>:-D$<JOIN:${refused_definitions},\n-D>>\n")
  foreach(n 0 1 2 3)
    add_test(NAME arena_make_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${refused_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/arena_make_refused.cpp)
    set_property(TEST arena_make_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/arena_make_refused.cpp")
    set_property(TEST arena_make_refused_${n} APPEND PROPERTY LABELS build-nothing)
    set_tests_properties(arena_make_refused_${n} PROPERTIES TIMEOUT 60)
    if(NOT n EQUAL 0)
      set_tests_properties(arena_make_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "an arena runs no destructor")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME arena_bench SOURCES benchmarks/arena_bench.cpp DEPS arena)
vtr_example(NAME arena_example SOURCES examples/arena_example.cpp DEPS arena
  OUTPUT examples/arena_example.out)
vtr_example(NAME arena_large SOURCES examples/arena_large.cpp DEPS arena
  OUTPUT examples/arena_large.out)
# The guide's example of a heap is the one that a reader on Linux would take.
vtr_example(NAME arena_guests SOURCES examples/arena_guests.cpp examples/guest_list.hpp
  DEPS arena gheap-linux OUTPUT examples/arena_guests.out)
vtr_example(NAME arena_pieces SOURCES examples/arena_pieces.cpp DEPS arena
  OUTPUT examples/arena_pieces.out)
vtr_example(NAME arena_room SOURCES examples/arena_room.cpp DEPS arena
  OUTPUT examples/arena_room.out FOOTPRINT arena)
vtr_example(NAME arena_order SOURCES examples/arena_order.cpp DEPS arena
  OUTPUT examples/arena_order.out)
vtr_example(NAME arena_late SOURCES examples/arena_late.cpp DEPS arena
  OUTPUT examples/arena_late.out)
vtr_example(NAME arena_guests_test SOURCES examples/arena_guests_test.cpp
  examples/guest_list.hpp DEPS arena OUTPUT examples/arena_guests_test.out)
