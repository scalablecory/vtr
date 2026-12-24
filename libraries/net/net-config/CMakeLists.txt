cmake_minimum_required(VERSION 3.28)
project(vtr-net-config VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-config KIND portable HEADER_ONLY
  DEPS core coro time buffer pools allocators random async-io executor sync ethernet ip netstack
       dhcp dhcp6 linklocal)
vtr_test(NAME net_config_test
  SOURCES tests/net_config_waits.cpp tests/net_config_leased.cpp tests/net_config_any.cpp
          tests/net_config_any6.cpp tests/net_config_judges.cpp
  DEPS net-config simulation TIMEOUT 60)
foreach(example coffee_machine router_comes_later)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp DEPS net-config simulation
              OUTPUT examples/${example}.out)
endforeach()
