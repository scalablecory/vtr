cmake_minimum_required(VERSION 3.28)
project(vtr-ntp-keeper VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ntp-keeper KIND portable
  DEPS core wide coro time timebase buffer random async-io executor dns network ntp
  SOURCES src/ask.cpp src/asking.cpp)
vtr_test(NAME ntp_keeper_asking_test SOURCES tests/ntp_keeper_asking_test.cpp DEPS ntp-keeper)
vtr_test(NAME ntp_keeper_test SOURCES tests/ntp_keeper_test.cpp DEPS ntp-keeper network-testing)
vtr_test(NAME ntp_keeper_trouble_test SOURCES tests/ntp_keeper_trouble_test.cpp
  DEPS ntp-keeper network-testing)
# The frames of a call, as linux-gcc and linux-clang build them, against tests/frames.json.
set(ntp_keeper_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(ntp_keeper_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(ntp_keeper_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND ntp_keeper_frames_key AND TARGET ntp_keeper_test)
  add_test(NAME ntp_keeper_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json
    $<TARGET_FILE:ntp_keeper_test> ${ntp_keeper_frames_key})
  set_tests_properties(ntp_keeper_frames PROPERTIES LABELS "build-target:ntp_keeper_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_test(NAME ntp_keeper_play_test SOURCES tests/ntp_keeper_play_test.cpp DEPS ntp-keeper)
vtr_fuzz(NAME ntp_asking_fuzz SOURCES fuzz/asking_fuzz.cpp DEPS ntp-keeper
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME ntp_keeper_bench SOURCES benchmarks/ntp_keeper_bench.cpp DEPS ntp-keeper)
# On the network of the system that is built for, over loopback; the network's own resolver is
# asked for an address, which it answers by itself.
vtr_test(NAME ntp_keeper_system_test SOURCES tests/ntp_keeper_system_test.cpp
  DEPS ntp-keeper net-system ASKS_NAMES)
vtr_example(NAME door_diary SOURCES examples/door_diary.cpp examples/office_clock.hpp
  DEPS ntp-keeper net-config net-config-testing OUTPUT examples/door_diary.out
  FOOTPRINT ntp-keeper)
vtr_example(NAME busy_line SOURCES examples/busy_line.cpp DEPS ntp-keeper network-testing
  OUTPUT examples/busy_line.out)
# Its servers are at port 123, which a program may have in a namespace of its own: on Linux alone.
set(clock_check_output OUTPUT examples/clock_check.out DRIVER examples/clock_check.py)
if(WIN32)
  set(clock_check_output "")
endif()
vtr_example(NAME clock_check SOURCES examples/clock_check.cpp examples/clock_check.hpp
  DEPS ntp-keeper net-system ASKS_NAMES ${clock_check_output})
vtr_example(NAME clock_check_test SOURCES examples/clock_check_test.cpp
  DEPS ntp-keeper network-testing OUTPUT examples/clock_check_test.out)
