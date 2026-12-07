cmake_minimum_required(VERSION 3.28)
project(vtr-http VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME http KIND portable DEPS core coro time async-io pools buffer SOURCES src/parser.cpp)
vtr_test(NAME http_test SOURCES tests/http_test.cpp DEPS http executor simulation)
vtr_fuzz(NAME http_parser_fuzz SOURCES fuzz/parser_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME http_hello SOURCES examples/hello.cpp DEPS http uring executor pools)
if(TARGET http_hello AND VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME http_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello>)
  set_tests_properties(http_interop PROPERTIES TIMEOUT 60)
endif()
