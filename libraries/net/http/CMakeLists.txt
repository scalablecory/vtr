cmake_minimum_required(VERSION 3.28)
project(vtr-http VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME http KIND portable DEPS core allocators arena coro time async-io pools buffer charconv
  parse SOURCES src/parser.cpp src/request_parser.cpp)
vtr_test(NAME http_test SOURCES tests/http_test.cpp DEPS http executor simulation)
vtr_test(NAME http_sources_test SOURCES tests/http_sources_test.cpp
  tests/http_sources_stream_test.cpp tests/http_sources_held_test.cpp
  tests/http_sources_kinds_test.cpp DEPS http executor simulation)
# The same waits on the native stack over the simulator and on io_uring sockets.
vtr_test(NAME http_sources_transport_test SOURCES tests/http_sources_transport_test.cpp
  DEPS http netstack executor simulation uring pools)
# A stream with only part of the http_sources capability must not compile, failing with the
# connection's own diagnostic (tests/http_sources_refused.cpp; cases 0, all of it, and 1,
# none, must compile). The flags are the test's, in a response file.
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND TARGET http_sources_test)
  set(sources_flags ${CMAKE_CURRENT_BINARY_DIR}/http_sources_refused_flags.rsp)
  set(sources_includes "$<TARGET_PROPERTY:http_sources_test,INCLUDE_DIRECTORIES>")
  set(sources_definitions "$<TARGET_PROPERTY:http_sources_test,COMPILE_DEFINITIONS>")
  file(GENERATE OUTPUT ${sources_flags} CONTENT
    "-I$<JOIN:${sources_includes},\n-I>\n$<$<BOOL:${sources_definitions}>:-D$<JOIN:${sources_definitions},\n-D>>\n")
  foreach(n 0 1 2 3 4 5)
    add_test(NAME http_sources_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${sources_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_sources_refused.cpp)
    set_property(TEST http_sources_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/http_sources_refused.cpp")
    set_property(TEST http_sources_refused_${n} APPEND PROPERTY LABELS build-nothing)
    set_tests_properties(http_sources_refused_${n} PROPERTIES TIMEOUT 60)
    if(n GREATER 1)
      set_tests_properties(http_sources_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "the stream has only part of the http_sources capability")
    endif()
  endforeach()
endif()
# Each server coroutine's frame against its budget (tests/frames.json), read from
# http_test's DWARF, for the compiler and build type of linux-gcc and linux-clang only:
# other flags (sanitizers, optimization) give other frames.
set(http_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT VTR_URING_RUNS)
  # no key: another target's frames (cross builds run under an emulator)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(http_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(http_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND http_frames_key)
  add_test(NAME http_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:http_test> ${http_frames_key})
  set_tests_properties(http_frames PROPERTIES LABELS "build-target:http_test" TIMEOUT 60
    SKIP_RETURN_CODE 77)
endif()
# The awaited kind's connection (its own instantiation) against tests/frames_awaited.json.
vtr_test(NAME http_awaited_test SOURCES tests/http_awaited_test.cpp DEPS http executor simulation)
vtr_test(NAME http_pulled_test SOURCES tests/http_pulled_test.cpp DEPS http executor simulation)
vtr_test(NAME http_mixed_test SOURCES tests/http_mixed_test.cpp DEPS http executor simulation)
vtr_test(NAME http_heads_test SOURCES tests/http_heads_test.cpp DEPS http executor simulation)
vtr_test(NAME http_always_fields_test SOURCES tests/http_always_fields_test.cpp DEPS http executor simulation)
vtr_test(NAME http_peer_test SOURCES tests/http_peer_test.cpp DEPS http executor simulation)
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND http_frames_key)
  add_test(NAME http_frames_awaited COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames_awaited.json
    $<TARGET_FILE:http_awaited_test> ${http_frames_key})
  set_tests_properties(http_frames_awaited PROPERTIES LABELS "build-target:http_awaited_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
  # The connection that waits for its buffers against tests/frames_sources.json.
  add_test(NAME http_frames_sources COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/frames/frames.py check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames_sources.json
    $<TARGET_FILE:http_sources_test> ${http_frames_key})
  set_tests_properties(http_frames_sources PROPERTIES LABELS "build-target:http_sources_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_test(NAME http_entries_test SOURCES tests/http_entries_test.cpp DEPS http executor simulation sync)
vtr_test(NAME http_failure_test SOURCES tests/http_failure_test.cpp DEPS http executor simulation)
vtr_test(NAME http_prepared_test SOURCES tests/http_prepared_test.cpp DEPS http)
vtr_test(NAME http_date_test SOURCES tests/http_date_test.cpp DEPS http)
vtr_test(NAME http_scan_test SOURCES tests/http_scan_test.cpp DEPS http)
# request_parser against head_parser: its cases and the parser fuzz corpus (which is also
# the request parser fuzz target's seeds), each whole and in every split.
vtr_test(NAME http_request_parser_test SOURCES tests/http_request_parser_test.cpp DEPS http parse)
if(TARGET http_request_parser_test)
  target_compile_definitions(http_request_parser_test PRIVATE
    VTR_HTTP_CORPUS="${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus")
endif()
vtr_test(NAME http_client_test SOURCES tests/http_client_test.cpp DEPS http executor simulation)
vtr_test(NAME http_pipeline_test SOURCES tests/http_pipeline_test.cpp DEPS http executor simulation sync)
# A prepared set with an invalid or owned field must not compile: each case is compiled
# and must fail with prepare's own diagnostic (case 0, a valid set, must compile).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  foreach(n 0 1 2 3 4) # prepared.hpp needs parser.hpp, which needs allocators' arena.hpp
    add_test(NAME http_prepared_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${VTR_ROOT}/libraries/core/allocators/include -I${VTR_ROOT}/libraries/core/core/include
      -I${VTR_ROOT}/libraries/core/arena/include -I${VTR_ROOT}/libraries/core/parse/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/http_prepared_refused.cpp)
    set_property(TEST http_prepared_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/http_prepared_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(http_prepared_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a prepared set holds an invalid field")
    endif()
    set_property(TEST http_prepared_refused_${n} APPEND PROPERTY LABELS build-nothing)
  endforeach()
endif()
vtr_fuzz(NAME http_parser_fuzz SOURCES fuzz/parser_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME http_request_parser_fuzz SOURCES fuzz/request_parser_fuzz.cpp DEPS http parse CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME http_scan_fuzz SOURCES fuzz/scan_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/scan_corpus)
vtr_fuzz(NAME http_response_fuzz SOURCES fuzz/response_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/response_corpus)
vtr_fuzz(NAME http_chunked_fuzz SOURCES fuzz/chunked_fuzz.cpp DEPS http CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/chunked_corpus)
vtr_fuzz(NAME http_pipeline_fuzz SOURCES fuzz/pipeline_fuzz.cpp DEPS http executor sync async-io CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/pipeline_corpus)
vtr_benchmark(NAME http_bench SOURCES benchmarks/http_bench.cpp DEPS http)
vtr_benchmark(NAME http_pipeline_bench SOURCES benchmarks/pipeline_bench.cpp DEPS http executor sync)
vtr_example(NAME http_hello SOURCES examples/hello.cpp DEPS http uring executor pools FOOTPRINT http)
# The interop tests run the examples on io_uring: not under qemu-user (VTR_URING_RUNS).
if(TARGET http_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello>)
  set_tests_properties(http_interop PROPERTIES TIMEOUT 60 LABELS "build-target:http_hello")
endif()
# The same server on uring::tcp_exchange_stream (decision 0054) through
# io::stream_as_byte_stream; the interop tests run against it too.
vtr_example(NAME http_hello_exchange SOURCES examples/hello_exchange.cpp DEPS http uring executor pools)
if(TARGET http_hello_exchange AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_interop_exchange COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello_exchange>)
  set_tests_properties(http_interop_exchange PROPERTIES TIMEOUT 60
    LABELS "build-target:http_hello_exchange")
endif()
vtr_benchmark(NAME http_uring_bench SOURCES benchmarks/uring_server_bench.cpp DEPS http uring executor pools)
vtr_example(NAME http_pipeline_client SOURCES examples/pipeline_client.cpp DEPS http uring executor sync pools)
if(TARGET http_pipeline_client AND TARGET http_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_nginx_peer COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/nginx_peer_test.py)
  set_tests_properties(http_nginx_peer PROPERTIES TIMEOUT 10 LABELS "build-nothing")
  add_test(NAME http_pipeline_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/pipeline_interop_test.py
    $<TARGET_FILE:http_pipeline_client> $<TARGET_FILE:http_hello>)
  set_tests_properties(http_pipeline_interop PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77
    LABELS "build-target:http_pipeline_client;build-target:http_hello")
endif()
if(TARGET http_pipeline_client AND TARGET http_hello_exchange AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_pipeline_interop_exchange COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/pipeline_interop_test.py
    $<TARGET_FILE:http_pipeline_client> $<TARGET_FILE:http_hello_exchange>)
  set_tests_properties(http_pipeline_interop_exchange PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77
    LABELS "build-target:http_pipeline_client;build-target:http_hello_exchange")
endif()
