cmake_minimum_required(VERSION 3.28)
project(vtr-net-config-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only, as `simulation` is, and a component of its own so that no image links that.
vtr_library(NAME net-config-testing KIND portable SOURCES src/core_turns.cpp
  DEPS core coro time buffer pools random async-io executor ethernet ip netstack dhcp dhcp6 dns
       mdns network net-config simulation)
vtr_test(NAME net_config_testing_test SOURCES tests/net_config_testing_test.cpp
  DEPS net-config-testing TIMEOUT 60)
vtr_example(NAME office_evening SOURCES examples/office_evening.cpp DEPS net-config-testing
            OUTPUT examples/office_evening.out FOOTPRINT net-config-testing)
vtr_example(NAME office_bad_days SOURCES examples/office_bad_days.cpp DEPS net-config-testing
            OUTPUT examples/office_bad_days.out)
vtr_example(NAME office_unplugged SOURCES examples/office_unplugged.cpp DEPS net-config-testing
            OUTPUT examples/office_unplugged.out)
vtr_benchmark(NAME net_config_testing_bench SOURCES benchmarks/net_config_testing_bench.cpp
              DEPS net-config-testing)
