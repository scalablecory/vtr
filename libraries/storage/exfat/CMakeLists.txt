cmake_minimum_required(VERSION 3.28)
project(vtr-exfat VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# `partition` and `drive` are for <vtr/exfat/drive.hpp> alone.
vtr_library(NAME exfat KIND portable HEADER_ONLY
  DEPS core buffer coro async-io block partition drive)
# The crash sweeps take most of the time; VTR_CRASH_DRAWS=16 multiplies their draws for a
# soak.
vtr_test(NAME exfat_test SOURCES tests/exfat_test.cpp DEPS exfat block TIMEOUT 600)
vtr_test(NAME exfat_check_test SOURCES tests/exfat_check_test.cpp DEPS exfat block)
vtr_test(NAME exfat_unmounted_test SOURCES tests/exfat_unmounted_test.cpp DEPS exfat block)
vtr_test(NAME exfat_cache_test SOURCES tests/exfat_cache_test.cpp DEPS exfat block)
vtr_test(NAME exfat_run_test SOURCES tests/exfat_run_test.cpp DEPS exfat block)
vtr_test(NAME exfat_mend_test SOURCES tests/exfat_mend_test.cpp DEPS exfat block)
vtr_test(NAME exfat_torn_test SOURCES tests/exfat_torn_test.cpp DEPS exfat block SHARDS 3)
vtr_test(NAME exfat_lookup_test SOURCES tests/exfat_lookup_test.cpp DEPS exfat block)
vtr_test(NAME exfat_space_test SOURCES tests/exfat_space_test.cpp DEPS exfat block)
vtr_test(NAME exfat_repair_check_test SOURCES tests/exfat_repair_check_test.cpp DEPS exfat block)
vtr_test(NAME exfat_step_test SOURCES tests/exfat_step_test.cpp DEPS exfat block REFUSES_NTH)
vtr_test(NAME exfat_flush_test SOURCES tests/exfat_flush_test.cpp DEPS exfat block REFUSES_NTH)
vtr_test(NAME exfat_unreadable_test SOURCES tests/exfat_unreadable_test.cpp
  DEPS exfat block simulation)
vtr_test(NAME exfat_copies_test SOURCES tests/exfat_copies_test.cpp DEPS exfat block)
vtr_test(NAME exfat_lost_test SOURCES tests/exfat_lost_test.cpp DEPS exfat block)
vtr_test(NAME exfat_stack_test SOURCES tests/exfat_stack_test.cpp DEPS exfat block)
# The guide's programs on cards that show why each of their steps is there.
vtr_test(NAME exfat_records_test SOURCES tests/exfat_records_test.cpp DEPS exfat block partition)
vtr_test(NAME exfat_clips_test SOURCES tests/exfat_clips_test.cpp DEPS exfat block)
# The coroutine frames in exfat_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in libraries/storage/fat/CMakeLists.txt: change both.
set(exfat_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(exfat_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(exfat_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND exfat_frames_key AND TARGET exfat_test)
  add_test(NAME exfat_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py
    check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:exfat_test>
    ${exfat_frames_key})
  set_tests_properties(exfat_frames PROPERTIES LABELS "build-target:exfat_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME exfat_fuzz SOURCES fuzz/exfat_fuzz.cpp DEPS exfat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME exfat_repair_fuzz SOURCES fuzz/exfat_repair_fuzz.cpp DEPS exfat block
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/exfat_repair_fuzz_corpus)
vtr_example(NAME exfat_first SOURCES examples/exfat_first.cpp DEPS exfat block
  OUTPUT examples/exfat_first.out FOOTPRINT exfat)
vtr_example(NAME exfat_card SOURCES examples/exfat_card.cpp DEPS exfat fat block partition
  OUTPUT examples/exfat_card.out)
vtr_example(NAME exfat_drive SOURCES examples/exfat_drive.cpp DEPS exfat block executor
  OUTPUT examples/exfat_drive.out)
vtr_example(NAME exfat_power SOURCES examples/exfat_power.cpp DEPS exfat block partition
  OUTPUT examples/exfat_power.out)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(exfat_cost_output "")
if(CMAKE_CXX_FLAGS OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # other frames: a sanitizer's, or another target's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(exfat_cost_output OUTPUT examples/exfat_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(exfat_cost_output OUTPUT examples/exfat_cost.clang.out)
endif()
vtr_example(NAME exfat_cost SOURCES examples/exfat_cost.cpp DEPS exfat block ${exfat_cost_output})
vtr_benchmark(NAME exfat_bench SOURCES benchmarks/exfat_bench.cpp DEPS exfat block)
