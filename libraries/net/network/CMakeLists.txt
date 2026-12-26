cmake_minimum_required(VERSION 3.28)
project(vtr-network VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME network KIND portable HEADER_ONLY
  DEPS core random coro time async-io buffer executor dns)
# On the network of the system that is built for. Each names uring, the sockets of the one
# there is so far: none is registered where there is no io_uring.
vtr_test(NAME network_test SOURCES tests/network_test.cpp DEPS network net-linux uring)
vtr_benchmark(NAME network_bench SOURCES benchmarks/network_bench.cpp DEPS network net-linux)
vtr_example(NAME network_first SOURCES examples/network_first.cpp DEPS network net-linux uring
  OUTPUT examples/network_first.out DRIVER examples/network_first.py FOOTPRINT network)
