cmake_minimum_required(VERSION 3.28)
project(vtr-http VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME http KIND portable DEPS core allocators arena coro time async-io pools buffer charconv
  parse SOURCES src/authority.cpp src/parser.cpp src/request_parser.cpp src/response.cpp
  src/response_more.cpp src/room.cpp)
vtr_test(NAME http_test SOURCES tests/http_test.cpp DEPS http executor simulation)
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
endif()
vtr_test(NAME http_entries_test SOURCES tests/http_entries_test.cpp DEPS http executor simulation sync)
vtr_test(NAME http_failure_test SOURCES tests/http_failure_test.cpp DEPS http executor simulation)
vtr_test(NAME http_refusals_test SOURCES tests/http_refusals_test.cpp DEPS http executor simulation)
vtr_test(NAME http_bodies_test SOURCES tests/http_bodies_test.cpp DEPS http executor simulation)
vtr_test(NAME http_cut_test SOURCES tests/http_cut_test.cpp DEPS http executor simulation)
vtr_test(NAME http_expect_test SOURCES tests/http_expect_test.cpp DEPS http executor simulation)
vtr_test(NAME http_held_test SOURCES tests/http_held_test.cpp DEPS http executor simulation)
vtr_test(NAME http_levels_test SOURCES tests/http_levels_test.cpp DEPS http executor simulation)
vtr_test(NAME http_room_test SOURCES tests/http_room_test.cpp DEPS http arena pools)
vtr_test(NAME http_ending_test SOURCES tests/http_ending_test.cpp DEPS http)
vtr_test(NAME http_stop_test SOURCES tests/http_stop_test.cpp DEPS http executor simulation)
vtr_test(NAME http_rooms_test SOURCES tests/http_rooms_test.cpp
  DEPS http executor simulation REFUSES_NTH)
vtr_test(NAME http_rooms_random_test SOURCES tests/http_rooms_random_test.cpp
  DEPS http executor netstack simulation tls-connect REFUSES_NTH)
vtr_test(NAME http_rooms_short_test SOURCES tests/http_rooms_short_test.cpp
  DEPS http executor netstack simulation tls-connect REFUSES_NTH)
vtr_test(NAME http_abandoned_read_test SOURCES tests/http_abandoned_read_test.cpp
  DEPS http executor simulation)
vtr_test(NAME http_kept_read_test SOURCES tests/http_kept_read_test.cpp
  DEPS http executor simulation)
vtr_test(NAME http_quiet_test SOURCES tests/http_quiet_test.cpp
  DEPS http executor pools simulation)
vtr_test(NAME http_kept_read_streams_test SOURCES tests/http_kept_read_streams_test.cpp
  DEPS http executor netstack simulation tls-connect)
vtr_test(NAME http_kept_read_linux_test SOURCES tests/http_kept_read_linux_test.cpp
  DEPS http uring executor pools)
vtr_test(NAME http_late_reset_test SOURCES tests/http_late_reset_test.cpp
  DEPS http executor netstack simulation tls-connect REFUSES_NTH)
vtr_test(NAME http_rooms_streams_test SOURCES tests/http_rooms_streams_test.cpp
  DEPS http netstack executor simulation)
vtr_test(NAME http_rooms_linux_test SOURCES tests/http_rooms_linux_test.cpp
  DEPS http uring executor)
vtr_test(NAME http_rooms_ends_test SOURCES tests/http_rooms_ends_test.cpp
  DEPS http executor simulation REFUSES_NTH)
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
if(VTR_COMPILE_TESTS)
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
vtr_example(NAME http_first SOURCES examples/http_first.cpp examples/word_counter.hpp DEPS http uring executor pools
  OUTPUT examples/http_first.out DRIVER examples/http_first.py)
vtr_example(NAME http_count_test SOURCES examples/http_count_test.cpp examples/word_counter.hpp DEPS http executor pools
  simulation OUTPUT examples/http_count_test.out)
vtr_example(NAME http_report SOURCES examples/http_report.cpp DEPS http uring executor pools
  OUTPUT examples/http_report.out DRIVER examples/http_report.py)
vtr_example(NAME http_bill SOURCES examples/http_bill.cpp DEPS http uring executor pools
  OUTPUT examples/http_bill.out DRIVER examples/http_bill.py)
vtr_example(NAME http_fetch SOURCES examples/http_fetch.cpp DEPS http uring executor pools arena
  OUTPUT examples/http_fetch.out DRIVER examples/http_fetch.py)
# The interop tests' servers and client, and the footprint gates' program (http's own, and
# those of http2, web and quic that check it holds none of theirs).
vtr_example(NAME http_hello SOURCES tests/http_hello_server.cpp DEPS http uring executor pools
  FOOTPRINT http)
# The interop tests run the examples on io_uring: not under qemu-user (VTR_URING_RUNS).
if(TARGET http_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello>)
  set_tests_properties(http_interop PROPERTIES TIMEOUT 60 LABELS "build-target:http_hello")
endif()
# The same answers from a streaming handler that writes text: what a program without rooms
# pays for its stream is measured on it.
vtr_example(NAME http_stream_hello SOURCES tests/http_stream_hello_server.cpp
  DEPS http uring executor pools)
if(TARGET http_stream_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_stream_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_stream_hello>)
  set_tests_properties(http_stream_interop PROPERTIES TIMEOUT 60
    LABELS "build-target:http_stream_hello")
endif()
# The same server on uring::tcp_exchange_stream (decision 0054) through
# io::stream_as_byte_stream; the interop tests run against it too.
vtr_example(NAME http_hello_exchange
  SOURCES tests/http_hello_exchange_server.cpp tests/http_exchange_listener.hpp
  DEPS http uring executor pools)
if(TARGET http_hello_exchange AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http_interop_exchange COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http_hello_exchange>)
  set_tests_properties(http_interop_exchange PROPERTIES TIMEOUT 60
    LABELS "build-target:http_hello_exchange")
endif()
vtr_benchmark(NAME http_uring_bench SOURCES benchmarks/uring_server_bench.cpp DEPS http uring executor pools)
vtr_example(NAME http_pipeline_client SOURCES tests/http_pipeline_client.cpp
  DEPS http uring executor sync pools)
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
