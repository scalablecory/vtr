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
vtr_test(NAME http2_connection_test SOURCES tests/connection_test.cpp DEPS http2)
vtr_test(NAME http2_priority_test SOURCES tests/priority_test.cpp DEPS http2)
vtr_test(NAME http2_adapter_test SOURCES tests/adapter_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_prepared_test SOURCES tests/prepared_test.cpp DEPS http2)
# A prepared set with a refused field must not compile, failing with prepare's own
# diagnostic (case 0, a valid set, must compile).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  foreach(n 0 1 2 3 4)
    add_test(NAME http2_prepared_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../http/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/prepared_refused.cpp)
    if(NOT n EQUAL 0)
      set_tests_properties(http2_prepared_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a prepared set holds an invalid field")
    endif()
  endforeach()
endif()
