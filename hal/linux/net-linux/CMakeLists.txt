cmake_minimum_required(VERSION 3.28)
project(vtr-net-linux VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-linux KIND hosted
  DEPS core coro time buffer random random-linux async-io executor dns dns-linux uring network x509
    x509-linux
  SOURCES src/console.cpp src/secret_file.cpp src/system_network.cpp)
# Each sets up a ring, and names uring for that: none is registered where there is no io_uring.
vtr_test(NAME net_linux_test SOURCES tests/net_linux_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_start_test SOURCES tests/net_linux_start_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_console_test SOURCES tests/net_linux_console_test.cpp DEPS net-linux uring)
vtr_test(NAME net_linux_secret_file_test SOURCES tests/net_linux_secret_file_test.cpp
  DEPS net-linux)
vtr_benchmark(NAME net_linux_bench SOURCES benchmarks/net_linux_bench.cpp DEPS net-linux)
vtr_example(NAME net_linux_first SOURCES examples/net_linux_first.cpp DEPS net-linux uring
  OUTPUT examples/net_linux_first.out DRIVER examples/net_linux_first.py FOOTPRINT net-linux)
vtr_example(NAME whos_there SOURCES examples/whos_there.cpp examples/knock.hpp
  DEPS net-linux uring OUTPUT examples/whos_there.out DRIVER examples/whos_there.py)
vtr_example(NAME net_app_test SOURCES examples/net_app_test.cpp examples/knock.hpp
  DEPS network-testing OUTPUT examples/net_app_test.out)
vtr_example(NAME thermometer_test SOURCES examples/thermometer_test.cpp
  DEPS network-testing OUTPUT examples/thermometer_test.out)
vtr_example(NAME net_linux_cost SOURCES examples/net_linux_cost.cpp DEPS net-linux uring
  OUTPUT examples/net_linux_cost.out)
