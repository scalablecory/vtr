cmake_minimum_required(VERSION 3.28)
project(vtr-kept VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One value that a program keeps on blocks or in raw flash (decision 0245). Header-only.
vtr_library(NAME kept KIND portable HEADER_ONLY DEPS core allocators buffer coro async-io flash)
vtr_test(NAME kept_test SOURCES tests/kept_test.cpp tests/kept_format_test.cpp
    tests/kept_damage_test.cpp tests/kept_unreadable_test.cpp
  DEPS kept block flash simulation)
vtr_test(NAME kept_power_test SOURCES tests/kept_power_test.cpp DEPS kept block flash simulation)
if(CMAKE_CROSSCOMPILING_EMULATOR AND TARGET kept_power_test) # fewer places, within the minute
  target_compile_definitions(kept_power_test PRIVATE KEPT_TESTS_EMULATED)
endif()
vtr_test(NAME kept_refused_test SOURCES tests/kept_refused_test.cpp
  DEPS kept block flash simulation allocators)
if(TARGET kept_refused_test)
  # It brings a page source of its own, in place of the build's (refused_frames.hpp).
  set_target_properties(kept_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(kept_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# The numbers of the rule in flash, against every way in which two broken saves in a row can go
# wrong, and three as far as fits a test (the README has the whole run). The last one has to
# lose a value: it leaves out a part of the rule.
if(VTR_BUILD_TESTS AND NOT CMAKE_CROSSCOMPILING)
  set(kept_search ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/kept_search.py)
  add_test(NAME kept_search_two COMMAND ${kept_search} --cuts 2 --starts 30)
  add_test(NAME kept_search_three COMMAND ${kept_search} --cuts 3 --starts 5)
  add_test(NAME kept_search_skip_same COMMAND ${kept_search} --cuts 2 --starts 5 --skip-same)
  set_tests_properties(kept_search_skip_same PROPERTIES
    PASS_REGULAR_EXPRESSION "2 broken saves in a row, 9 places for marks: a value is lost")
  set_tests_properties(kept_search_two kept_search_three kept_search_skip_same PROPERTIES
    LABELS "build-nothing" TIMEOUT 60)
endif()
vtr_fuzz(NAME kept_fuzz SOURCES fuzz/kept_fuzz.cpp DEPS kept block flash simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME kept_first SOURCES examples/kept_first.cpp DEPS kept flash simulation
  OUTPUT examples/kept_first.out FOOTPRINT kept)
vtr_example(NAME kept_score SOURCES examples/kept_score.cpp DEPS kept uring executor
  OUTPUT examples/kept_score.out DRIVER examples/kept_score.py)
vtr_example(NAME kept_versions SOURCES examples/kept_versions.cpp DEPS kept flash simulation
  OUTPUT examples/kept_versions.out)
vtr_benchmark(NAME kept_bench SOURCES benchmarks/kept_bench.cpp DEPS kept block flash simulation)
