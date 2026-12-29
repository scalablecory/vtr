cmake_minimum_required(VERSION 3.28)
project(vtr-network-testing VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Hosted-only, as `simulation` is, and a component of its own so that no program links that.
vtr_library(NAME network-testing KIND portable
  DEPS core coro time buffer pools random async-io executor sync dns mdns http network ntp simulation
       timebase crypto x509 tls tls-stream tls-connect
  SOURCES src/made_up_network.cpp src/made_up_ports.cpp src/made_up_links.cpp
          src/made_up_neighbor.cpp src/datagram_server.cpp src/private_server.cpp src/server.cpp
          src/test_authority.cpp src/web_server.cpp)
foreach(t network_testing_test network_testing_server_test network_testing_links_test)
  vtr_test(NAME ${t} SOURCES tests/${t}.cpp DEPS network-testing)
endforeach()
vtr_benchmark(NAME network_testing_bench SOURCES benchmarks/network_testing_bench.cpp
  DEPS network-testing)
vtr_example(NAME many_seeds SOURCES examples/many_seeds.cpp DEPS network-testing
  OUTPUT examples/many_seeds.out FOOTPRINT network-testing)
