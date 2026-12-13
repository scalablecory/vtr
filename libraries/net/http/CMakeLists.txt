cmake_minimum_required(VERSION 3.28)
project(vtr-http VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME http KIND portable DEPS core allocators coro time async-io pools buffer SOURCES src/parser.cpp)
vtr_test(NAME http_test SOURCES tests/http_test.cpp DEPS http executor simulation)
vtr_test(NAME http_prepared_test SOURCES tests/prepared_test.cpp DEPS http)
vtr_test(NAME http_client_test SOURCES tests/client_test.cpp DEPS http executor simulation)
vtr_test(NAME http_pipeline_test SOURCES tests/pipeline_test.cpp DEPS http executor simulation sync)
# A prepared set with an invalid or owned field must not compile: each case is compiled
# and must fail with prepare's own diagnostic (case 0, a valid set, must compile).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  foreach(n 0 1 2 3 4) # prepared.hpp needs only the standard library and parser.hpp
    add_test(NAME http_prepared_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/prepared_refused.cpp)
    if(NOT n EQUAL 0)
      set_tests_properties(http_prepared_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a prepared set holds an invalid field")
    endif()
  endforeach()
  # A limits::max_fields over max_fields_storage must not compile (case 0, the limit,
  # must), and the diagnostic must be field_limit's.
  foreach(n 0 1 2)
    add_test(NAME http_limits_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/limits_refused.cpp)
    set_tests_properties(http_limits_refused_${n} PROPERTIES LABELS "build-target:http_test")
    if(NOT n EQUAL 0)
      set_tests_properties(http_limits_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "max_fields_over_max_fields_storage")
    endif()
  endforeach()
endif()
vtr_fuzz(NAME http_parser_fuzz SOURCES fuzz/parser_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME http_scan_fuzz SOURCES fuzz/scan_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/scan_corpus)
vtr_fuzz(NAME http_response_fuzz SOURCES fuzz/response_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/response_corpus)
vtr_fuzz(NAME http_chunked_fuzz SOURCES fuzz/chunked_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/chunked_corpus)
vtr_fuzz(NAME http_pipeline_fuzz SOURCES fuzz/pipeline_fuzz.cpp DEPS http executor sync async-io CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/pipeline_corpus)
vtr_benchmark(NAME http_bench SOURCES benchmarks/http_bench.cpp DEPS http)
vtr_benchmark(NAME http_pipeline_bench SOURCES benchmarks/pipeline_bench.cpp DEPS http executor sync)
vtr_example(NAME http_hello SOURCES examples/hello.cpp DEPS http uring executor pools FOOTPRINT http)
# The interop tests run the examples on io_uring: not under qemu-user (VTR_URING_RUNS).
if(TARGET http_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME http_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello>)
  set_tests_properties(http_interop PROPERTIES TIMEOUT 60)
endif()
vtr_example(NAME http_pipeline_client SOURCES examples/pipeline_client.cpp DEPS http uring executor sync pools)
if(TARGET http_pipeline_client AND TARGET http_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_pipeline_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/pipeline_interop_test.py
    $<TARGET_FILE:http_pipeline_client> $<TARGET_FILE:http_hello>)
  set_tests_properties(http_pipeline_interop PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
endif()
