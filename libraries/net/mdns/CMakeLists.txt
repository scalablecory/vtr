cmake_minimum_required(VERSION 3.28)
project(vtr-mdns VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME mdns KIND portable HEADER_ONLY DEPS core dns random allocators coro time async-io pools
  charconv)
vtr_test(NAME mdns_test SOURCES tests/mdns_test.cpp tests/mdns_codec_test.cpp
         tests/mdns_rerun_test.cpp tests/mdns_reach_test.cpp
         tests/mdns_sweep_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns6_test SOURCES tests/mdns6_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns_sd_test SOURCES tests/mdns_sd_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns_split_test SOURCES tests/mdns_split_test.cpp DEPS mdns netstack executor simulation TIMEOUT 300)
vtr_test(NAME mdns_browse_test SOURCES tests/mdns_browse_test.cpp tests/mdns_browse_all_test.cpp
         tests/mdns_browse_hosts_test.cpp tests/mdns_browse_places_test.cpp
         tests/mdns_browse_none_test.cpp tests/mdns_answer_test.cpp tests/mdns_text_test.cpp
         DEPS mdns)
vtr_test(NAME mdns_heard_test SOURCES tests/mdns_heard_test.cpp DEPS mdns netstack executor simulation)
vtr_test(NAME mdns_shared_test SOURCES tests/mdns_shared_test.cpp DEPS mdns netstack executor simulation)
# The responder's coroutine frames in mdns_sd_test, as linux-gcc and linux-clang build it,
# against tests/frames.json.
set(mdns_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(mdns_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(mdns_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND mdns_frames_key AND TARGET mdns_sd_test)
  add_test(NAME mdns_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:mdns_sd_test> ${mdns_frames_key})
  set_tests_properties(mdns_frames PROPERTIES LABELS "build-target:mdns_sd_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
# The responder's message handling (review P9A-13): run() over a socket stub fed the input.
vtr_fuzz(NAME mdns_responder_fuzz SOURCES fuzz/responder_fuzz.cpp DEPS mdns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME mdns_browse_fuzz SOURCES fuzz/browse_fuzz.cpp DEPS mdns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/browse_corpus)
vtr_fuzz(NAME mdns_text_fuzz SOURCES fuzz/text_fuzz.cpp DEPS mdns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/text_corpus)
vtr_benchmark(NAME mdns_bench SOURCES benchmarks/mdns_bench.cpp DEPS mdns)
vtr_example(NAME mdns_example SOURCES examples/mdns_example.cpp DEPS mdns
  OUTPUT examples/mdns_example.out FOOTPRINT mdns)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device
  vtr_example(NAME mdns_first SOURCES examples/mdns_first.cpp
    DEPS mdns netstack executor desk-board
    OUTPUT examples/mdns_first.out DRIVER examples/mdns_first.py)
  if(TEST mdns_first_runs) # tools/netns/example_net.py skips it where Linux gives no such network
    set_tests_properties(mdns_first_runs PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
vtr_example(NAME mdns_ipv6 SOURCES examples/mdns_ipv6.cpp
  DEPS mdns netstack executor simulation OUTPUT examples/mdns_ipv6.out)
foreach(example mdns_house mdns_watch mdns_twins mdns_life mdns_strangers mdns_crowd
        mdns_app_test)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/name_tag.hpp
    examples/small_house.hpp examples/finder.hpp
    DEPS mdns netstack executor sync simulation OUTPUT examples/${example}.out)
endforeach()
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(mdns_cost_output "")
if(CMAKE_CXX_FLAGS OR WIN32 OR CMAKE_CROSSCOMPILING)
  # no output: a sanitizer's frames, Windows', or another processor's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(mdns_cost_output OUTPUT examples/mdns_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(mdns_cost_output OUTPUT examples/mdns_cost.clang.out)
endif()
vtr_example(NAME mdns_cost SOURCES examples/mdns_cost.cpp examples/small_house.hpp
  examples/finder.hpp
  DEPS mdns netstack executor simulation ${mdns_cost_output})
