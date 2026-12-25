cmake_minimum_required(VERSION 3.28)
project(vtr-drive VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A medium with its volume, for any file system (decision 0245). Header-only. `fat` depends on it
# for <vtr/fat/drive.hpp>; only the tests here depend on `fat`.
vtr_library(NAME drive KIND portable HEADER_ONLY
  DEPS core allocators buffer charconv coro async-io partition)
vtr_test(NAME drive_test SOURCES tests/drive_test.cpp tests/drive_open_test.cpp
  DEPS drive block fat)
vtr_test(NAME drive_files_test SOURCES tests/drive_files_test.cpp DEPS drive block fat)
# The coroutine frames in drive_files_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in libraries/storage/fat/CMakeLists.txt: change both.
set(drive_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(drive_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(drive_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND drive_frames_key AND TARGET drive_files_test)
  add_test(NAME drive_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py
    check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:drive_files_test>
    ${drive_frames_key})
  set_tests_properties(drive_frames PROPERTIES LABELS "build-target:drive_files_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_example(NAME drive_choose SOURCES examples/drive_choose.cpp DEPS drive block fat executor
  OUTPUT examples/drive_choose.out)
vtr_benchmark(NAME drive_bench SOURCES benchmarks/drive_bench.cpp DEPS drive block fat executor)
vtr_fuzz(NAME drive_fuzz SOURCES fuzz/drive_fuzz.cpp DEPS drive block fat executor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_test(NAME drive_step_test SOURCES tests/drive_step_test.cpp DEPS drive block fat REFUSES_NTH)
vtr_test(NAME drive_refused_test SOURCES tests/drive_refused_test.cpp
  DEPS drive block fat allocators)
if(TARGET drive_refused_test)
  # It brings a page source of its own, in place of the build's (refused_frames.hpp).
  set_target_properties(drive_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(drive_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
