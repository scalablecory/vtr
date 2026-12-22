cmake_minimum_required(VERSION 3.28)
project(vtr-uring VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME uring KIND hosted DEPS async-io coro pools
  SOURCES src/ring.cpp src/net.cpp src/tap.cpp src/doorbell.cpp src/block.cpp
  src/buffer_ring.cpp src/exchange.cpp)
vtr_test(NAME uring_exchange_test SOURCES tests/uring_exchange_test.cpp
  tests/uring_exchange_progress.cpp DEPS uring pools)
vtr_test(NAME uring_selected_exchange_test SOURCES tests/uring_selected_exchange_test.cpp
  DEPS uring pools simulation executor)
vtr_test(NAME uring_test SOURCES tests/uring_test.cpp DEPS uring pools executor simulation)
vtr_test(NAME uring_ipv6_test SOURCES tests/uring_ipv6_test.cpp DEPS uring pools)
vtr_test(NAME uring_descriptor_test SOURCES tests/uring_descriptor_test.cpp DEPS uring pools)
vtr_test(NAME uring_block_test SOURCES tests/block_file_test.cpp DEPS uring pools)
vtr_test(NAME uring_tap_test SOURCES tests/tap_test.cpp DEPS uring pools)
# The tests below run rings too: registered only where io_uring exists (VTR_URING_RUNS,
# not under qemu-user).
if(TARGET uring_tap_test AND VTR_URING_RUNS)
  # Replace the plain registration with one that runs inside a network namespace.
  set_tests_properties(uring_tap_test PROPERTIES DISABLED TRUE)
  add_test(NAME uring_tap_netns COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/netns/run_in_netns.py --tap vtrtap0 -- $<TARGET_FILE:uring_tap_test>)
  set_tests_properties(uring_tap_netns PROPERTIES LABELS "netns;build-target:uring_tap_test"
    TIMEOUT 60)
endif()
vtr_example(NAME tcp_echo SOURCES examples/tcp_echo.cpp DEPS uring pools FOOTPRINT uring)
vtr_example(NAME udp_echo SOURCES examples/udp_echo.cpp DEPS uring pools)
if(TARGET tcp_echo AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME uring_echo_examples COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/echo_examples_test.py $<TARGET_FILE_DIR:tcp_echo>)
  set_tests_properties(uring_echo_examples PROPERTIES
    LABELS "build-target:tcp_echo;build-target:udp_echo")
endif()
vtr_benchmark(NAME uring_bench SOURCES benchmarks/uring_bench.cpp DEPS uring pools)
