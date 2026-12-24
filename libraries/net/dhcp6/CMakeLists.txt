cmake_minimum_required(VERSION 3.28)
project(vtr-dhcp6 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dhcp6 KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dhcp6_test SOURCES tests/dhcp6_test.cpp DEPS dhcp6 netstack executor simulation TIMEOUT 300)
vtr_fuzz(NAME dhcp6_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dhcp6 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME dhcp6_example SOURCES examples/dhcp6_example.cpp DEPS dhcp6
  OUTPUT examples/dhcp6_example.out FOOTPRINT dhcp6)
foreach(example dhcp6_first dhcp6_names dhcp6_app_test)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/small_office6.hpp
    DEPS dhcp6 netstack executor simulation OUTPUT examples/${example}.out)
endforeach()
foreach(example dhcp6_watch dhcp6_losses)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/address_watch6.hpp
    examples/small_office6.hpp
    DEPS dhcp6 netstack executor simulation OUTPUT examples/${example}.out)
endforeach()
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(dhcp6_cost_output "")
if(CMAKE_CXX_FLAGS)
  # no output: a sanitizer's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dhcp6_cost_output OUTPUT examples/dhcp6_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dhcp6_cost_output OUTPUT examples/dhcp6_cost.clang.out)
endif()
vtr_example(NAME dhcp6_cost SOURCES examples/dhcp6_cost.cpp examples/small_office6.hpp
  DEPS dhcp6 netstack executor simulation ${dhcp6_cost_output})
vtr_benchmark(NAME dhcp6_bench SOURCES benchmarks/dhcp6_bench.cpp DEPS dhcp6)
