cmake_minimum_required(VERSION 3.28)
project(vtr-sd VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SD memory cards (phase 13b, decision 0080): the protocol's commands and registers, the
# host-controller concept, and the card as an io::block_device. Header-only; the
# controllers are drivers (hal/sdhci).
vtr_library(NAME sd KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME sd_test SOURCES tests/sd_test.cpp tests/sd_high_speed_test.cpp
  tests/sd_exchange_test.cpp DEPS sd executor pools simulation block)
vtr_test(NAME sd_volume_test SOURCES tests/sd_volume_test.cpp
  DEPS sd executor pools simulation block fat)
vtr_test(NAME sd_table_test SOURCES tests/sd_table_test.cpp
  DEPS sd executor pools simulation block fat exfat partition)
vtr_test(NAME sd_refused_test SOURCES tests/sd_refused_test.cpp
  DEPS sd executor pools simulation allocators)
if(TARGET sd_refused_test)
  # It brings a page source of its own, in place of the build's, and the default pool has to
  # use that one under the sanitizers as well.
  set_target_properties(sd_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(sd_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# The card's coroutine frames in sd_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in libraries/platform/usb/CMakeLists.txt: change both.
set(sd_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(sd_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(sd_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND sd_frames_key AND TARGET sd_test)
  add_test(NAME sd_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:sd_test> ${sd_frames_key})
  set_tests_properties(sd_frames PROPERTIES LABELS "build-target:sd_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME sd_response_fuzz SOURCES fuzz/response_fuzz.cpp DEPS sd executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME sd_bench SOURCES benchmarks/sd_bench.cpp DEPS sd executor pools simulation)
vtr_example(NAME sd_first SOURCES examples/sd_first.cpp examples/card_facts.hpp
  DEPS sd block executor simulation OUTPUT examples/sd_first.out FOOTPRINT sd)
vtr_example(NAME sd_log SOURCES examples/sd_log.cpp
  DEPS sd block fat partition executor simulation OUTPUT examples/sd_log.out)
vtr_example(NAME sd_trouble SOURCES examples/sd_trouble.cpp
  DEPS sd block executor simulation OUTPUT examples/sd_trouble.out)
vtr_example(NAME sd_pi SOURCES examples/sd_pi.cpp examples/card_facts.hpp
  DEPS sd block sdhci executor bcm2835 BOARD aarch64)
