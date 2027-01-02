cmake_minimum_required(VERSION 3.28)
project(vtr-iocp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME iocp KIND hosted DEPS async-io allocators coro pools
  SOURCES src/port.cpp src/net.cpp src/doorbell.cpp src/receive.cpp)
target_link_libraries(vtr_iocp PUBLIC ws2_32 mswsock ntdll)
foreach(name IN ITEMS contract ownership port doorbell limits unattached cancel_race
    processor receive)
  vtr_test(NAME iocp_${name}_test DEPS iocp pools
    SOURCES tests/iocp_${name}_test.cpp tests/iocp_native_helpers.cpp)
endforeach()
vtr_example(NAME iocp_echo SOURCES examples/iocp_echo.cpp DEPS iocp pools
  OUTPUT examples/iocp_echo.out)
vtr_example(NAME iocp_first SOURCES examples/iocp_first.cpp DEPS iocp executor pools
  OUTPUT examples/iocp_first.out DRIVER examples/iocp_first.py)
foreach(name IN ITEMS limits datagrams threads cost errors)
  vtr_example(NAME iocp_${name} SOURCES examples/iocp_${name}.cpp
    DEPS iocp executor pools OUTPUT examples/iocp_${name}.out)
endforeach()
foreach(name IN ITEMS iocp_bench iocp_wait_bench)
  vtr_benchmark(NAME ${name} SOURCES benchmarks/${name}.cpp DEPS iocp pools)
endforeach()
