cmake_minimum_required(VERSION 3.28)
project(vtr-executor VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME executor KIND portable HEADER_ONLY DEPS core coro time async-io)
vtr_test(NAME executor_test SOURCES tests/executor_test.cpp DEPS executor simulation)
vtr_test(NAME executor_exception_test SOURCES tests/executor_exception_test.cpp
  DEPS executor simulation)
if(TARGET executor_test)
  find_package(Threads REQUIRED)
  target_link_libraries(executor_test PRIVATE Threads::Threads)
endif()
# The ownership checks that cost a climb of the heap (VTR_DEBUG_ASSERT), in a binary of
# their own so no program compiles the inline heap code both ways.
vtr_test(NAME timer_owner_test SOURCES tests/timer_owner_test.cpp DEPS executor simulation)
if(TARGET timer_owner_test)
  target_compile_definitions(timer_owner_test PRIVATE VTR_DEBUG_CHECKS)
endif()
vtr_benchmark(NAME executor_bench SOURCES benchmarks/executor_bench.cpp DEPS executor simulation)
vtr_example(NAME ticker SOURCES examples/ticker.cpp DEPS executor RUN FOOTPRINT executor)
