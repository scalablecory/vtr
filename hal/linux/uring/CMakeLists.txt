cmake_minimum_required(VERSION 3.28)
project(vtr-uring VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME uring KIND hosted DEPS async-io allocators coro pools
  SOURCES src/ring.cpp src/net.cpp src/tap.cpp src/doorbell.cpp src/block.cpp
  src/buffer_ring.cpp src/exchange.cpp src/multishot.cpp src/hold_datagrams.cpp
  src/waiting.cpp src/never_fragment.cpp src/receive.cpp
  src/receive_buffers.cpp src/flow_trial.cpp)
vtr_test(NAME uring_receive_test SOURCES tests/uring_receive_test.cpp DEPS uring pools)
vtr_test(NAME uring_never_fragment_test SOURCES tests/uring_never_fragment_test.cpp DEPS uring)
vtr_test(NAME uring_exchange_test SOURCES tests/uring_exchange_test.cpp
  tests/uring_exchange_progress.cpp DEPS uring pools)
vtr_test(NAME uring_test SOURCES tests/uring_test.cpp DEPS uring pools)
vtr_test(NAME uring_kernel_test SOURCES tests/uring_kernel_test.cpp DEPS uring)
vtr_test(NAME uring_levels_test SOURCES tests/uring_levels_test.cpp DEPS uring pools)
# Its own ring.cpp, which counts, stands for the library's (ring_counts.hpp).
vtr_test(NAME uring_counts_test SOURCES tests/uring_counts_test.cpp src/ring.cpp
  DEPS uring executor pools)
if(TARGET uring_counts_test)
  target_compile_definitions(uring_counts_test PRIVATE VTR_URING_COUNTS)
endif()
vtr_test(NAME uring_ipv6_test SOURCES tests/uring_ipv6_test.cpp DEPS uring pools)
vtr_test(NAME uring_reuse_port_test SOURCES tests/uring_reuse_port_test.cpp DEPS uring pools)
vtr_test(NAME uring_descriptor_test SOURCES tests/uring_descriptor_test.cpp DEPS uring pools)
vtr_test(NAME uring_multishot_test SOURCES tests/uring_multishot_test.cpp DEPS uring pools)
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
vtr_example(NAME uring_first SOURCES examples/uring_first.cpp DEPS uring executor pools
  OUTPUT examples/uring_first.out)
# Its own image (made when absent), a file of somebody else's, and one that is not there.
vtr_example(NAME uring_disk SOURCES examples/uring_disk.cpp DEPS uring executor pools
  ARGS uring_guide.img ${CMAKE_CURRENT_SOURCE_DIR}/examples/uring_disk.cpp missing.img
  OUTPUT examples/uring_disk.out)
vtr_example(NAME uring_udp SOURCES examples/uring_udp.cpp DEPS uring executor pools
  OUTPUT examples/uring_udp.out FOOTPRINT uring)
vtr_benchmark(NAME uring_bench SOURCES benchmarks/uring_bench.cpp DEPS uring pools)
