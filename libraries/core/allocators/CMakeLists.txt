cmake_minimum_required(VERSION 3.28)
project(vtr-allocators VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME allocators KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME allocators_test SOURCES tests/allocators_test.cpp DEPS allocators)
vtr_test(NAME allocator_family_test SOURCES tests/family_test.cpp DEPS allocators TIMEOUT 300)
vtr_test(NAME allocators_arena_test SOURCES tests/allocators_arena_test.cpp DEPS allocators)
vtr_test(NAME allocators_chunk_heap_test SOURCES tests/allocators_chunk_heap_test.cpp DEPS allocators)
# make<T> of a type with a destructor must not compile, failing with make's own diagnostic
# (case 0, a trivially destructible type, must compile).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  foreach(n 0 1 2)
    add_test(NAME allocators_make_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../core/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/allocators_make_refused.cpp)
    set_tests_properties(allocators_make_refused_${n} PROPERTIES LABELS "build-target:allocators_arena_test")
    if(NOT n EQUAL 0)
      set_tests_properties(allocators_make_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "an arena runs no destructor")
    endif()
  endforeach()
endif()
vtr_benchmark(NAME allocators_bench SOURCES benchmarks/allocators_bench.cpp DEPS allocators)
vtr_example(NAME allocators_example SOURCES examples/allocators_example.cpp DEPS allocators RUN FOOTPRINT allocators)
