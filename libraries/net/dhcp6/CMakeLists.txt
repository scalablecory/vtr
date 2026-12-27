cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp6 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp6 KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp6_test SOURCES tests/dhcp6_test.cpp tests/dhcp6_codec_test.cpp
  tests/dhcp6_sweep_test.cpp
  DEPS dhcp6 netstack executor simulation TIMEOUT 300)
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
vtr_example(NAME dhcp6_example SOURCES examples/dhcp6_example.cpp DEPS dhcp6
  OUTPUT examples/dhcp6_example.out FOOTPRINT dhcp6)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device, with dnsmasq at its other end
  foreach(example dhcp6_first dhcp6_watch)
    vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/tap_machine.hpp
      examples/address_watch6.hpp
      DEPS dhcp6 netstack executor uring random-linux
      OUTPUT examples/${example}.out DRIVER examples/${example}.py)
    if(TEST ${example}_runs) # tools/netns/example_net.py skips it where Linux gives no such
      set_tests_properties(${example}_runs PROPERTIES SKIP_RETURN_CODE 77) # network
    endif()
  endforeach()
endif()
foreach(example dhcp6_names dhcp6_app_test dhcp6_manners dhcp6_losses)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/address_watch6.hpp
    examples/small_office6.hpp
    DEPS dhcp6 netstack executor simulation OUTPUT examples/${example}.out)
endforeach()
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(dhcp6_cost_output "")
if(CMAKE_CXX_FLAGS OR WIN32 OR CMAKE_CROSSCOMPILING)
  # no output: a sanitizer's frames, Windows', or another processor's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dhcp6_cost_output OUTPUT examples/dhcp6_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dhcp6_cost_output OUTPUT examples/dhcp6_cost.clang.out)
endif()
vtr_example(NAME dhcp6_cost SOURCES examples/dhcp6_cost.cpp examples/small_office6.hpp
  DEPS dhcp6 netstack executor simulation ${dhcp6_cost_output})
vtr_benchmark(NAME dhcp6_bench SOURCES benchmarks/dhcp6_bench.cpp DEPS dhcp6)
