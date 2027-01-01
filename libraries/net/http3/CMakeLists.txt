cmake_minimum_required(VERSION 3.28)
project(vtr-http3 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0125: HTTP/3 (RFC 9114), a sans-I/O server connection over a quic::connection,
# its field sections through qpack into http's request type.
vtr_library(NAME http3 KIND portable DEPS core allocators arena async-io coro pools http qpack
  quic SOURCES src/frame.cpp src/connection.cpp src/request.cpp src/response.cpp
  src/arriving.cpp)
vtr_test(NAME http3_frame_test SOURCES tests/http3_frame_test.cpp DEPS http3)
vtr_test(NAME http3_connection_test SOURCES tests/http3_connection_test.cpp DEPS http3 random)
vtr_test(NAME http3_steps_test SOURCES tests/http3_steps_test.cpp DEPS http3 random)
vtr_test(NAME http3_streams_test SOURCES tests/http3_streams_test.cpp DEPS http3 random)
vtr_test(NAME http3_pulled_test SOURCES tests/http3_pulled_test.cpp DEPS http3 random)
vtr_test(NAME http3_arriving_test SOURCES tests/http3_arriving_test.cpp DEPS http3 random)
vtr_test(NAME http3_blocked_test SOURCES tests/http3_blocked_test.cpp DEPS http3 random)
vtr_test(NAME http3_memory_test SOURCES tests/http3_memory_test.cpp DEPS http3 random)
# The server over the simulator's datagrams, QUIC's handshake from its test double.
vtr_test(NAME http3_server_test SOURCES tests/http3_server_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_server_bounds_test SOURCES tests/http3_server_bounds_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_refused_frame_test SOURCES tests/http3_refused_frame_test.cpp
  DEPS http3 executor simulation random REFUSES_NTH)
vtr_test(NAME http3_server_sessions_test SOURCES tests/http3_server_sessions_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_server_many_test SOURCES tests/http3_server_many_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_server_stop_test SOURCES tests/http3_server_stop_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_server_cut_test SOURCES tests/http3_server_cut_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_cut_test SOURCES tests/http3_cut_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_late_status_test SOURCES tests/http3_late_status_test.cpp
  DEPS http3 executor simulation random REFUSES_NTH)
vtr_test(NAME http3_refused_head_test SOURCES tests/http3_refused_head_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_unread_body_test SOURCES tests/http3_unread_body_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_flush_lost_test SOURCES tests/http3_flush_lost_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_flushed_test SOURCES tests/http3_flushed_test.cpp
  DEPS http3 executor simulation random REFUSES_NTH)
vtr_test(NAME http3_rounds_test SOURCES tests/http3_rounds_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_server_alone_test SOURCES tests/http3_server_alone_test.cpp
  DEPS http3 executor simulation random)
vtr_test(NAME http3_for_one_test SOURCES tests/http3_for_one_test.cpp
  DEPS http3 executor simulation random)
# What depends on when a datagram was sent, again over a socket whose sends cost less together:
# quic's driver has several on their way there (http3_server_scenario.hpp).
foreach(test http3_server http3_server_many http3_server_stop http3_cut http3_flush_lost
    http3_flushed http3_refused_frame http3_rounds)
  set(refuses "")
  if(test STREQUAL "http3_flushed" OR test STREQUAL "http3_refused_frame")
    set(refuses REFUSES_NTH)
  endif()
  vtr_test(NAME ${test}_together_test SOURCES tests/${test}_test.cpp
    DEPS http3 executor simulation random ${refuses})
  if(TARGET ${test}_together_test)
    target_compile_definitions(${test}_together_test PRIVATE SENDS_TOGETHER=1)
  endif()
endforeach()
vtr_benchmark(NAME http3_bench SOURCES benchmarks/http3_bench.cpp DEPS http3)
# HTTP/3 driven from a loop of one's own over quic's in-memory link: the footprint gate's
# program.
vtr_example(NAME http3_connection SOURCES examples/http3_connection.cpp DEPS http3
  OUTPUT examples/http3_connection.out FOOTPRINT http3)
# The guide's first program: a weather station over HTTP/3 on io_uring, asked by curl with
# HTTP/3 (skipped without it).
vtr_example(NAME http3_first SOURCES examples/http3_first.cpp examples/station.hpp
  DEPS http3 http uring executor pools random-linux x509 net-system OUTPUT examples/http3_first.out
  DRIVER examples/http3_first.py)
if(TARGET http3_first AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  set_tests_properties(http3_first_runs PROPERTIES SKIP_RETURN_CODE 77)
endif()
# The same handler tested over simulated datagrams, the handshake's double and virtual time.
vtr_example(NAME http3_test SOURCES examples/http3_test.cpp examples/station.hpp
  DEPS http3 http executor pools simulation random OUTPUT examples/http3_test.out)
vtr_fuzz(NAME http3_frame_fuzz SOURCES fuzz/http3_frame_fuzz.cpp DEPS http3
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# The server connection over quic's in-memory harness: what a client writes on its streams.
vtr_fuzz(NAME http3_server_fuzz SOURCES fuzz/http3_server_fuzz.cpp DEPS http3 random
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/server_corpus)
