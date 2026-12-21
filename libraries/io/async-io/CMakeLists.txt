cmake_minimum_required(VERSION 3.28)
project(vtr-async-io VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME async-io KIND portable HEADER_ONLY DEPS core buffer coro time)
vtr_test(NAME async_io_test SOURCES tests/async_io_test.cpp tests/async_io_legacy_test.cpp tests/async_io_packet_test.cpp tests/async_io_stream_test.cpp tests/async_io_adapters_test.cpp DEPS async-io pools)
# It replaces operator new, which ThreadSanitizer's runtime defines too: it does not link there.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME async_io_adapter_allocation_test SOURCES tests/async_io_adapter_allocation_test.cpp DEPS async-io pools)
endif()
vtr_test(NAME async_io_acquire_test SOURCES tests/async_io_acquire_test.cpp DEPS async-io pools executor simulation)
vtr_example(NAME async_io_example SOURCES examples/async_io_example.cpp DEPS async-io RUN FOOTPRINT async-io)
vtr_benchmark(NAME async_io_bench SOURCES benchmarks/async_io_bench.cpp DEPS async-io)
vtr_fuzz(NAME address_text_fuzz SOURCES fuzz/address_fuzz.cpp DEPS async-io
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
