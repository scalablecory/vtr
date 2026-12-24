cmake_minimum_required(VERSION 3.28)
project(vtr-http3 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0125: HTTP/3 (RFC 9114), a sans-I/O server connection over a quic::connection,
# its field sections through qpack into http's request type.
vtr_library(NAME http3 KIND portable DEPS core allocators arena async-io coro pools http qpack
  quic SOURCES src/frame.cpp src/connection.cpp src/request.cpp src/response.cpp)
vtr_test(NAME http3_frame_test SOURCES tests/http3_frame_test.cpp DEPS http3)
vtr_test(NAME http3_connection_test SOURCES tests/http3_connection_test.cpp DEPS http3 random)
vtr_test(NAME http3_steps_test SOURCES tests/http3_steps_test.cpp DEPS http3 random)
vtr_test(NAME http3_pulled_test SOURCES tests/http3_pulled_test.cpp DEPS http3 random)
# The server over the simulator's datagrams, QUIC's handshake from its test double.
vtr_test(NAME http3_server_test SOURCES tests/http3_server_test.cpp
  DEPS http3 executor simulation random)
vtr_benchmark(NAME http3_bench SOURCES benchmarks/http3_bench.cpp DEPS http3)
vtr_example(NAME http3_hello SOURCES examples/hello.cpp DEPS http3 RUN FOOTPRINT http3)
vtr_fuzz(NAME http3_frame_fuzz SOURCES fuzz/http3_frame_fuzz.cpp DEPS http3
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# The server connection over quic's in-memory harness: what a client writes on its streams.
vtr_fuzz(NAME http3_server_fuzz SOURCES fuzz/http3_server_fuzz.cpp DEPS http3 random
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/server_corpus)
