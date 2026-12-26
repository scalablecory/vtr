cmake_minimum_required(VERSION 3.28)
project(vtr-dns-windows VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns-windows KIND hosted
  DEPS core random allocators coro time async-io pools executor dns iocp iphelper
  SOURCES src/system_resolver.cpp)
vtr_test(NAME dns_windows_test SOURCES tests/dns_windows_test.cpp DEPS dns-windows ASKS_NAMES)
# Names that need no server: no question leaves the machine.
vtr_example(NAME dns_windows_host SOURCES examples/dns_windows_host.cpp
  DEPS dns-windows random-windows ASKS_NAMES
  ARGS localhost 192.0.2.7 nowhere.invalid grinder.local
  OUTPUT examples/dns_windows_host.out)
vtr_example(NAME dns_windows_knock SOURCES examples/dns_windows_knock.cpp
  DEPS dns-windows random-windows ASKS_NAMES
  OUTPUT examples/dns_windows_knock.out)
vtr_benchmark(NAME dns_windows_bench SOURCES benchmarks/dns_windows_bench.cpp
  DEPS dns-windows random-windows ASKS_NAMES)
