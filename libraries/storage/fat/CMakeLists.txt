cmake_minimum_required(VERSION 3.28)
project(vtr-fat VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# `partition` and `drive` are for <vtr/fat/drive.hpp> alone.
vtr_library(NAME fat KIND portable HEADER_ONLY
  DEPS core buffer coro async-io block charconv partition drive)
vtr_test(NAME fat_test SOURCES tests/fat_test.cpp DEPS fat block pools)
vtr_test(NAME fat_unmounted_test SOURCES tests/fat_unmounted_test.cpp DEPS fat block)
vtr_test(NAME fat_cache_test SOURCES tests/fat_cache_test.cpp DEPS fat block)
vtr_test(NAME fat_directory_test SOURCES tests/fat_directory_test.cpp DEPS fat block)
vtr_test(NAME fat_names_test SOURCES tests/fat_names_test.cpp DEPS fat block)
vtr_test(NAME fat_space_test SOURCES tests/fat_space_test.cpp DEPS fat block)
vtr_test(NAME fat_run_test SOURCES tests/fat_run_test.cpp DEPS fat block)
# The crash sweeps (every write of a workload, several fault draws, repair and writes after
# each cut): most of the component's test time, so a test of their own.
# VTR_CRASH_DRAWS=16 multiplies their draws for a soak.
vtr_test(NAME fat_crash_test SOURCES tests/fat_crash_test.cpp DEPS fat block)
vtr_test(NAME fat_claims_test SOURCES tests/fat_claims_test.cpp DEPS fat block)
vtr_test(NAME fat_torn_test SOURCES tests/fat_torn_test.cpp DEPS fat block)
if(CMAKE_CROSSCOMPILING_EMULATOR AND TARGET fat_torn_test) # fewer draws, within the minute
  target_compile_definitions(fat_torn_test PRIVATE FAT_TESTS_EMULATED)
endif()
vtr_test(NAME fat_rename_test SOURCES tests/fat_rename_test.cpp DEPS fat block)
vtr_test(NAME fat_step_test SOURCES tests/fat_step_test.cpp DEPS fat block REFUSES_NTH)
vtr_test(NAME fat_flush_test SOURCES tests/fat_flush_test.cpp DEPS fat block REFUSES_NTH)
vtr_test(NAME fat_unreadable_test SOURCES tests/fat_unreadable_test.cpp
  DEPS fat block simulation)
vtr_test(NAME fat_copies_test SOURCES tests/fat_copies_test.cpp DEPS fat block)
vtr_test(NAME fat_lost_directory_test SOURCES tests/fat_lost_directory_test.cpp DEPS fat block)
vtr_test(NAME fat_stack_test SOURCES tests/fat_stack_test.cpp DEPS fat block)
vtr_test(NAME fat_repair_check_test SOURCES tests/fat_repair_check_test.cpp DEPS fat block)
# The coroutine frames in fat_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in libraries/storage/exfat/CMakeLists.txt: change both.
set(fat_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(fat_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(fat_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND fat_frames_key AND TARGET fat_test)
  add_test(NAME fat_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py
    check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:fat_test>
    ${fat_frames_key})
  set_tests_properties(fat_frames PROPERTIES LABELS "build-target:fat_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME fat_fuzz SOURCES fuzz/fat_fuzz.cpp DEPS fat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME fat_repair_fuzz SOURCES fuzz/fat_repair_fuzz.cpp DEPS fat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/fat_repair_fuzz_corpus)
vtr_example(NAME fat_first SOURCES examples/fat_first.cpp DEPS fat block
  OUTPUT examples/fat_first.out FOOTPRINT fat)
# It reads the card.img that fat_first writes, in the directory both tests run in.
vtr_example(NAME fat_card SOURCES examples/fat_card.cpp DEPS fat block partition uring executor
  OUTPUT examples/fat_card.out DRIVER examples/fat_card.py)
if(TEST fat_card_runs)
  set_tests_properties(fat_first_runs PROPERTIES FIXTURES_SETUP fat_card_image)
  set_tests_properties(fat_card_runs PROPERTIES FIXTURES_REQUIRED fat_card_image)
endif()
vtr_example(NAME fat_station SOURCES examples/fat_station.cpp DEPS fat block executor
  OUTPUT examples/fat_station.out FOOTPRINT drive)
vtr_example(NAME fat_log SOURCES examples/fat_log.cpp DEPS fat block executor
  OUTPUT examples/fat_log.out)
vtr_example(NAME fat_trouble SOURCES examples/fat_trouble.cpp DEPS fat block
  OUTPUT examples/fat_trouble.out)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(fat_cost_output "")
if(CMAKE_CXX_FLAGS OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # other frames: a sanitizer's, or another target's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(fat_cost_output OUTPUT examples/fat_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(fat_cost_output OUTPUT examples/fat_cost.clang.out)
endif()
vtr_example(NAME fat_cost SOURCES examples/fat_cost.cpp DEPS fat block ${fat_cost_output})
# The README's table of sizes (tests/sizes.json): tools/footprint/size_table.py fat.
vtr_size_programs(NAME fat_size SOURCE tests/fat_size_programs.cpp PARTS 0 1 2 3 4 5
  DEPS fat block)
vtr_benchmark(NAME fat_bench SOURCES benchmarks/fat_bench.cpp DEPS fat block
  COUNTS benchmarks/counts.json)
