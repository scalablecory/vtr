cmake_minimum_required(VERSION 3.28)
project(vtr-linklocal VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME linklocal KIND portable HEADER_ONLY DEPS core random coro time async-io)
vtr_test(NAME linklocal_test SOURCES tests/linklocal_test.cpp DEPS linklocal executor simulation
         TIMEOUT 60)
vtr_test(NAME linklocal_stack_test SOURCES tests/linklocal_stack.cpp
         DEPS linklocal netstack executor simulation TIMEOUT 60)
vtr_example(NAME linklocal_example SOURCES examples/linklocal_example.cpp DEPS linklocal RUN
            FOOTPRINT linklocal)
vtr_benchmark(NAME linklocal_bench SOURCES benchmarks/linklocal_bench.cpp DEPS linklocal)
