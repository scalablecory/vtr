cmake_minimum_required(VERSION 3.28)
project(vtr-coro VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# One source: the boundary every promise's unhandled_exception calls
# (vtr_coro_keep_exception, async_frame.hpp), out of line so throw-trace's capture wraps it.
vtr_library(NAME coro KIND portable DEPS core allocators SOURCES src/async_frame.cpp)
vtr_test(NAME coro_test SOURCES tests/coro_test.cpp DEPS coro)
vtr_test(NAME coro_exception_test SOURCES tests/coro_exception_test.cpp DEPS coro)
vtr_test(NAME coro_elide_test SOURCES tests/coro_elide_test.cpp DEPS coro)
vtr_benchmark(NAME coro_bench SOURCES benchmarks/coro_bench.cpp DEPS coro)
vtr_example(NAME coro_example SOURCES examples/coro_example.cpp DEPS coro RUN FOOTPRINT coro)
