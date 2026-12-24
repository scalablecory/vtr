cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp6 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp6 KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp6_test SOURCES tests/dhcp6_test.cpp DEPS dhcp6 netstack executor simulation TIMEOUT 300)
# The client's coroutine frames in dhcp6_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in ../dhcp/CMakeLists.txt: change both.
set(dhcp6_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dhcp6_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dhcp6_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND dhcp6_frames_key AND TARGET dhcp6_test)
  add_test(NAME dhcp6_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:dhcp6_test> ${dhcp6_frames_key})
  set_tests_properties(dhcp6_frames PROPERTIES LABELS "build-target:dhcp6_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME dhcp6_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dhcp6 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME dhcp6_example SOURCES examples/dhcp6_example.cpp DEPS dhcp6 RUN FOOTPRINT dhcp6)
vtr_benchmark(NAME dhcp6_bench SOURCES benchmarks/dhcp6_bench.cpp DEPS dhcp6)
