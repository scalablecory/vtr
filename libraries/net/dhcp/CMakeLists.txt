cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp_test SOURCES tests/dhcp_test.cpp tests/dhcp_readdress_test.cpp
         tests/dhcp_lease_times_test.cpp tests/dhcp_refusal_test.cpp
         tests/dhcp_sweep_test.cpp tests/dhcp_link_local_test.cpp
         DEPS dhcp netstack executor simulation TIMEOUT 300)
# The client's coroutine frames in dhcp_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in ../dhcp6/CMakeLists.txt: change both.
set(dhcp_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dhcp_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dhcp_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND dhcp_frames_key AND TARGET dhcp_test)
  add_test(NAME dhcp_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:dhcp_test> ${dhcp_frames_key})
  set_tests_properties(dhcp_frames PROPERTIES LABELS "build-target:dhcp_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME dhcp_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dhcp CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME dhcp_example SOURCES examples/dhcp_example.cpp DEPS dhcp
  OUTPUT examples/dhcp_example.out FOOTPRINT dhcp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device, with dnsmasq at its other end
  foreach(example dhcp_first dhcp_watch)
    vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/tap_machine.hpp
      examples/address_watch.hpp
      DEPS dhcp netstack executor sync uring random-linux
      OUTPUT examples/${example}.out DRIVER examples/${example}.py)
    if(TEST ${example}_runs) # tools/netns/example_net.py skips it where Linux gives no such
      set_tests_properties(${example}_runs PROPERTIES SKIP_RETURN_CODE 77) # network
    endif()
  endforeach()
endif()
vtr_example(NAME dhcp_losses SOURCES examples/dhcp_losses.cpp examples/small_office.hpp
  DEPS dhcp netstack executor simulation OUTPUT examples/dhcp_losses.out)
foreach(example dhcp_manners dhcp_restart dhcp_app_test)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/address_watch.hpp
    examples/small_office.hpp
    DEPS dhcp netstack executor sync simulation OUTPUT examples/${example}.out)
endforeach()
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(dhcp_cost_output "")
if(CMAKE_CXX_FLAGS OR WIN32)
  # no output: a sanitizer's frames, or Windows'
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dhcp_cost_output OUTPUT examples/dhcp_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dhcp_cost_output OUTPUT examples/dhcp_cost.clang.out)
endif()
vtr_example(NAME dhcp_cost SOURCES examples/dhcp_cost.cpp examples/small_office.hpp
  DEPS dhcp netstack executor simulation ${dhcp_cost_output})
vtr_benchmark(NAME dhcp_bench SOURCES benchmarks/dhcp_bench.cpp DEPS dhcp)
