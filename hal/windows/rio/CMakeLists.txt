cmake_minimum_required(VERSION 3.28)
project(vtr-rio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME rio KIND hosted DEPS iocp async-io pools allocators
  SOURCES src/engine.cpp src/stream.cpp src/datagram.cpp src/registered_pool.cpp)
foreach(name IN ITEMS batch contract datagram failure growth slot stream)
  vtr_test(NAME rio_${name}_test DEPS rio coro
    SOURCES tests/rio_${name}_test.cpp ../iocp/tests/iocp_loopback_only.cpp)
endforeach()
vtr_example(NAME rio_echo SOURCES examples/rio_echo.cpp ../iocp/tests/iocp_loopback_only.cpp
  DEPS rio coro OUTPUT examples/rio_echo.out)
vtr_example(NAME rio_first SOURCES examples/rio_first.cpp ../iocp/tests/iocp_loopback_only.cpp
  DEPS rio executor random-windows OUTPUT examples/rio_first.out)
foreach(name IN ITEMS bursts segments cost)
  vtr_example(NAME rio_${name} SOURCES examples/rio_${name}.cpp
    ../iocp/tests/iocp_loopback_only.cpp
    DEPS rio executor OUTPUT examples/rio_${name}.out)
endforeach()
foreach(name IN ITEMS rio_bench rio_growth_bench rio_server_bench)
  vtr_benchmark(NAME ${name} SOURCES benchmarks/${name}.cpp ../iocp/tests/iocp_loopback_only.cpp
    DEPS rio coro)
endforeach()
