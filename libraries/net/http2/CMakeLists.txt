cmake_minimum_required(VERSION 3.28)
project(vtr-http2 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME http2 KIND portable DEPS http SOURCES src/hpack.cpp src/connection.cpp)
vtr_test(NAME http2_hpack_test SOURCES tests/hpack_test.cpp DEPS http2)
if(TARGET http2_hpack_test)
  # The whole hpack-test-case corpus when it is installed (decision 0048), else the
  # vendored stories 00 to 03 of each encoder.
  set(corpus "${CMAKE_CURRENT_SOURCE_DIR}/tests/hpack-test-case")
  if(EXISTS "$ENV{HOME}/.local/opt/hpack-test-case/raw-data")
    set(corpus "$ENV{HOME}/.local/opt/hpack-test-case")
  endif()
  target_compile_definitions(http2_hpack_test PRIVATE VTR_HPACK_CORPUS="${corpus}")
endif()
