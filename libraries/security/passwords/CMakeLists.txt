cmake_minimum_required(VERSION 3.28)
project(vtr-passwords VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME passwords KIND portable HEADER_ONLY
  DEPS core coro time random allocators async-io executor sync crypto)
vtr_test(NAME passwords_keeper_test SOURCES tests/passwords_keeper_test.cpp
  DEPS passwords simulation)
# Its page source is one that refuses, so it is a program of its own.
vtr_test(NAME passwords_memory_test SOURCES tests/passwords_memory_test.cpp
  DEPS passwords simulation)
if(TARGET passwords_memory_test)
  set_target_properties(passwords_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(passwords_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_benchmark(NAME passwords_bench SOURCES benchmarks/passwords_bench.cpp
  DEPS passwords random-system)
vtr_example(NAME club_door SOURCES examples/club_door.cpp DEPS passwords net-system
  OUTPUT examples/club_door.out FOOTPRINT passwords)
vtr_example(NAME club_rush SOURCES examples/club_rush.cpp DEPS passwords net-system
  OUTPUT examples/club_rush.out)
