cmake_minimum_required(VERSION 3.28)
project(vtr-i2s VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# I2S concepts (decision 0088): a stream port that plays and captures buffers of frames
# back to back and reports gaps, a simulated controller with a far end and faults, and the
# contract suite.
vtr_library(NAME i2s KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME i2s_test SOURCES tests/i2s_test.cpp DEPS i2s pools)
vtr_test(NAME i2s_stream_test SOURCES tests/i2s_stream_test.cpp DEPS i2s executor simulation)
# The frames of play and record, as linux-gcc and linux-clang build them, against
# tests/frames.json.
set(i2s_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(i2s_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(i2s_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND i2s_frames_key AND TARGET i2s_stream_test)
  add_test(NAME i2s_stream_frames COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json
    $<TARGET_FILE:i2s_stream_test> ${i2s_frames_key})
  set_tests_properties(i2s_stream_frames PROPERTIES LABELS "build-target:i2s_stream_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_benchmark(NAME i2s_bench SOURCES benchmarks/i2s_bench.cpp DEPS i2s pools)
vtr_example(NAME i2s_first SOURCES examples/i2s_first.cpp examples/i2s_tone.hpp
  DEPS i2s executor simulation OUTPUT examples/i2s_first.out FOOTPRINT i2s)
vtr_example(NAME i2s_meter SOURCES examples/i2s_meter.cpp DEPS i2s executor simulation
  OUTPUT examples/i2s_meter.out)
vtr_example(NAME i2s_pi SOURCES examples/i2s_pi.cpp DEPS i2s executor bcm2835
  BOARD aarch64)
vtr_example(NAME i2s_tone_pico2 SOURCES examples/i2s_tone_pico2.cpp examples/i2s_tone.hpp
  DEPS i2s executor pico2 BOARD arm)
vtr_example(NAME i2s_tea_pico2 SOURCES examples/i2s_tea_pico2.cpp examples/i2s_tea_pico2.hpp
  examples/i2s_tea.hpp DEPS i2s executor gpio pico2 BOARD arm)
vtr_test(NAME i2s_pico2_test SOURCES tests/i2s_pico2_test.cpp
  DEPS i2s executor gpio pico2 async-io core coro)
