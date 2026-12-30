cmake_minimum_required(VERSION 3.28)
project(vtr-net-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME net-windows KIND hosted
  DEPS core coro time random random-windows async-io executor crypto dns dns-windows iocp iphelper
    network secrets secrets-windows sync x509 x509-windows
  SOURCES src/console.cpp src/cores_socket.cpp src/neighborhood.cpp src/processor.cpp src/secret_file.cpp
          src/system_cores.cpp src/system_network.cpp)
target_link_libraries(vtr_net_windows PUBLIC mincore) # QueryInterruptTime
# The suite makes a resolver: it asks nobody, but it has the sockets to do so.
vtr_test(NAME net_windows_test SOURCES tests/net_windows_test.cpp DEPS net-system ASKS_NAMES)
vtr_test(NAME net_windows_links_test SOURCES tests/net_windows_links_test.cpp
  DEPS net-system neighbors TIMEOUT 60)
vtr_test(NAME net_windows_console_test SOURCES tests/net_windows_console_test.cpp DEPS net-system)
vtr_test(NAME net_windows_secret_file_test SOURCES tests/net_windows_secret_file_test.cpp
  DEPS net-system)
vtr_test(NAME net_windows_cores_test SOURCES tests/net_windows_cores_test.cpp
  DEPS net-system sync TIMEOUT 60)
vtr_benchmark(NAME net_windows_bench SOURCES benchmarks/net_windows_bench.cpp DEPS net-system)
# The programs of net-linux's guide that stay on loopback: the same sources do the same here.
set(guide ../../linux/net-linux/examples)
vtr_example(NAME net_windows_guide_test SOURCES ${guide}/net_app_test.cpp DEPS network-testing
  OUTPUT ${guide}/net_app_test.out)
vtr_example(NAME net_windows_guide_hour SOURCES ${guide}/thermometer_test.cpp
  DEPS network-testing OUTPUT ${guide}/thermometer_test.out)
vtr_example(NAME net_windows_guide_cost SOURCES ${guide}/net_linux_cost.cpp DEPS net-system
  ASKS_NAMES OUTPUT tests/guide_cost.out)
# Built alone: it listens for everybody, which no test does here.
vtr_example(NAME net_windows_guide_tickets SOURCES ${guide}/ticket_machine.cpp DEPS net-system sync)
