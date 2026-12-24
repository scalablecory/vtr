cmake_minimum_required(VERSION 3.28)
project(vtr-iocp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME iocp KIND hosted DEPS async-io allocators coro
  SOURCES src/port.cpp src/net.cpp src/doorbell.cpp)
target_link_libraries(vtr_iocp PUBLIC ws2_32 mswsock ntdll)
foreach(name IN ITEMS contract ownership port doorbell limits)
  vtr_test(NAME iocp_${name}_test DEPS iocp pools
    SOURCES tests/iocp_${name}_test.cpp tests/iocp_native_helpers.cpp
      tests/iocp_loopback_only.cpp)
endforeach()
vtr_example(NAME iocp_echo SOURCES examples/iocp_echo.cpp tests/iocp_loopback_only.cpp
  DEPS iocp pools OUTPUT examples/iocp_echo.out)
foreach(name IN ITEMS first limits datagrams threads cost errors)
  vtr_example(NAME iocp_${name} SOURCES examples/iocp_${name}.cpp tests/iocp_loopback_only.cpp
    DEPS iocp executor pools OUTPUT examples/iocp_${name}.out)
endforeach()
foreach(name IN ITEMS iocp_bench iocp_wait_bench)
  vtr_benchmark(NAME ${name} SOURCES benchmarks/${name}.cpp tests/iocp_loopback_only.cpp
    DEPS iocp pools)
endforeach()
