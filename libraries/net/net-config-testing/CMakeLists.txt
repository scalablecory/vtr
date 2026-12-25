cmake_minimum_required(VERSION 3.28)
project(vtr-net-config-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only, as `simulation` is, and a component of its own so that no image links that.
vtr_library(NAME net-config-testing KIND portable HEADER_ONLY
  DEPS core coro time buffer pools random async-io executor ethernet ip netstack dhcp dhcp6 mdns
       net-config simulation)
vtr_test(NAME net_config_testing_test SOURCES tests/net_config_testing_test.cpp
  DEPS net-config-testing TIMEOUT 60)
