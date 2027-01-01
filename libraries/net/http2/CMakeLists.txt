cmake_minimum_required(VERSION 3.28)
project(vtr-http2 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME http2 KIND portable DEPS http arena charconv field-coding
  SOURCES src/hpack.cpp src/connection.cpp src/connection_receive.cpp src/connection_pieces.cpp
  src/connection_headers.cpp src/connection_send.cpp src/connection_lines.cpp)
vtr_test(NAME http2_hpack_test SOURCES tests/http2_hpack_test.cpp DEPS http2)
if(TARGET http2_hpack_test)
  # The whole hpack-test-case corpus when it is installed (decision 0048), else the
  # vendored stories 00 to 03 of each encoder.
  set(corpus "${CMAKE_CURRENT_SOURCE_DIR}/tests/hpack-test-case")
  if(EXISTS "$ENV{HOME}/.local/opt/hpack-test-case/raw-data")
    set(corpus "$ENV{HOME}/.local/opt/hpack-test-case")
  endif()
  target_compile_definitions(http2_hpack_test PRIVATE VTR_HPACK_CORPUS="${corpus}")
  # The whole corpus is 69 MB of JSON: about a minute in a debug build, more under ASan.
  set_tests_properties(http2_hpack_test PROPERTIES TIMEOUT 600)
endif()
vtr_test(NAME http2_connection_test SOURCES tests/http2_connection_test.cpp DEPS http2)
vtr_test(NAME http2_pieces_test SOURCES tests/http2_pieces_test.cpp DEPS http2)
vtr_test(NAME http2_priority_test SOURCES tests/http2_priority_test.cpp DEPS http2)
vtr_test(NAME http2_adapter_test SOURCES tests/http2_adapter_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_awaited_test SOURCES tests/http2_awaited_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_heads_test SOURCES tests/http2_heads_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_peer_test SOURCES tests/http2_peer_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_altsvc_test SOURCES tests/http2_altsvc_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_pool_test SOURCES tests/http2_pool_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_told_test SOURCES tests/http2_told_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_bodies_test SOURCES tests/http2_bodies_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_streaming_test SOURCES tests/http2_streaming_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_held_test SOURCES tests/http2_held_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_flushed_test SOURCES tests/http2_flushed_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_ending_test SOURCES tests/http2_ending_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_cut_test SOURCES tests/http2_cut_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_lost_test SOURCES tests/http2_lost_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_unread_body_test SOURCES tests/http2_unread_body_test.cpp
         DEPS http2 executor simulation)
vtr_test(NAME http2_late_status_test SOURCES tests/http2_late_status_test.cpp
         DEPS http2 executor simulation REFUSES_NTH)
vtr_test(NAME http2_last_words_test SOURCES tests/http2_last_words_test.cpp
         DEPS http2 executor simulation)
vtr_test(NAME http2_room_test SOURCES tests/http2_room_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_rooms_test SOURCES tests/http2_rooms_test.cpp
  DEPS http2 netstack executor simulation REFUSES_NTH)
# How a handler says that it takes rooms: case 0 compiles, and each other case is refused with
# the message that says what to write.
if(TARGET http2_rooms_test AND VTR_COMPILE_TESTS)
  set(rooms_flags ${CMAKE_CURRENT_BINARY_DIR}/rooms_refused_flags.rsp)
  set(rooms_includes "$<TARGET_PROPERTY:http2_rooms_test,INCLUDE_DIRECTORIES>")
  file(GENERATE OUTPUT ${rooms_flags} CONTENT "-I$<JOIN:${rooms_includes},\n-I>\n")
  set(rooms_refused_1 "says that it takes rooms: .http::room_stream auto& out")
  set(rooms_refused_2 "let the other stream.. take .http::plain_stream auto& out")
  set(rooms_refused_3 "static constexpr bool takes_rooms = true")
  set(rooms_refused_4 "${rooms_refused_1}")
  set(rooms_refused_5 "${rooms_refused_3}")
  foreach(n RANGE 5)
    add_test(NAME http2_rooms_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} @${rooms_flags}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/http2_rooms_refused.cpp)
    set_tests_properties(http2_rooms_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/http2_rooms_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(http2_rooms_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${rooms_refused_${n}}")
    endif()
  endforeach()
endif()
vtr_test(NAME http2_rooms_ends_test SOURCES tests/http2_rooms_ends_test.cpp
  DEPS http2 executor simulation REFUSES_NTH)
vtr_test(NAME http2_rooms_random_test SOURCES tests/http2_rooms_random_test.cpp
  DEPS http2 executor simulation)
vtr_test(NAME http2_rooms_linux_test SOURCES tests/http2_rooms_linux_test.cpp
  DEPS http2 uring executor)
vtr_test(NAME http2_for_one_test SOURCES tests/http2_for_one_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_refusal_test SOURCES tests/http2_refusal_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_refused_frame_test SOURCES tests/http2_refused_frame_test.cpp
  DEPS http2 executor simulation REFUSES_NTH)
vtr_test(NAME http2_window_test SOURCES tests/http2_window_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_places_test SOURCES tests/http2_places_test.cpp DEPS http2 executor simulation)
vtr_test(NAME http2_places_random_test SOURCES tests/http2_places_random_test.cpp
  DEPS http2 executor simulation)
vtr_test(NAME http2_next_stream_test SOURCES tests/http2_next_stream_test.cpp
  DEPS http2 simulation)
vtr_test(NAME http2_edges_test SOURCES tests/http2_edges_test.cpp DEPS http2)
vtr_fuzz(NAME http2_hpack_fuzz SOURCES fuzz/hpack_fuzz.cpp DEPS http2 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/hpack_corpus)
vtr_fuzz(NAME http2_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS http2 CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/connection_corpus)
vtr_benchmark(NAME http2_bench SOURCES benchmarks/http2_bench.cpp DEPS http2)
vtr_benchmark(NAME http2_stream_bench SOURCES benchmarks/http2_stream_bench.cpp
  DEPS http2 executor pools simulation)
vtr_example(NAME http2_first SOURCES examples/http2_first.cpp examples/station.hpp
  DEPS http2 http uring executor pools OUTPUT examples/http2_first.out
  DRIVER examples/http2_first.py)
vtr_example(NAME http2_rooms SOURCES examples/http2_rooms.cpp examples/rooms.hpp
  DEPS http2 http uring executor pools OUTPUT examples/http2_rooms.out
  DRIVER examples/http2_rooms.py)
vtr_example(NAME http2_test SOURCES examples/http2_test.cpp examples/station.hpp
  DEPS http2 http executor pools arena simulation OUTPUT examples/http2_test.out)
# The interop tests' servers and the footprint gates' program (http2's own, and quic's
# that checks it holds none of quic).
vtr_example(NAME http2_hello SOURCES tests/http2_hello_server.cpp
  DEPS http2 uring executor pools FOOTPRINT http2)
if(TARGET http2_hello AND VTR_BUILD_TESTS)
  # h2spec (pinned by SHA-256, decision 0048) and curl against the server on io_uring
  # sockets; each tool that is absent is skipped, never passed. Not under qemu-user, which
  # has no io_uring (VTR_URING_RUNS).
  if(VTR_URING_RUNS)
    add_test(NAME http2_interop COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http2_hello>)
    set_tests_properties(http2_interop PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
      LABELS "build-target:http2_hello")
  endif()
  # Single-protocol builds (phase 11): the HTTP/2 server carries no HTTP/1.1 parser.
  add_test(NAME http2_only_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:http2_hello>
    --forbid "head_parser::" --forbid "chunked_decoder::" --forbid "response_parser::"
    --forbid "parse_trailers" --require "vtr::http2::connection::receive")
  set_tests_properties(http2_only_footprint PROPERTIES
    LABELS "footprint;build-target:http2_hello" TIMEOUT 60)
endif()
# The same interop against a streaming handler (each body read as its DATA arrives):
# h2spec's flow-control cases against stream windows reopened only as the handler reads.
vtr_example(NAME http2_stream_hello SOURCES tests/http2_stream_hello_server.cpp
  DEPS http2 uring executor pools)
if(TARGET http2_stream_hello AND VTR_BUILD_TESTS AND VTR_URING_RUNS)
  add_test(NAME http2_stream_interop COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py $<TARGET_FILE:http2_stream_hello>)
  set_tests_properties(http2_stream_interop PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
    LABELS "build-target:http2_stream_hello")
endif()
if(TARGET http_hello AND VTR_BUILD_TESTS)
  # ... and the HTTP/1.1 server carries no HTTP/2 (no frame layer, HPACK or Huffman code).
  add_test(NAME http1_only_footprint COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:http_hello>
    --forbid "vtr::http2::" --forbid "hpack" --require "head_parser::feed")
  set_tests_properties(http1_only_footprint PROPERTIES
    LABELS "footprint;build-target:http_hello" TIMEOUT 60)
endif()
vtr_test(NAME http2_prepared_test SOURCES tests/http2_prepared_test.cpp DEPS http2)
# A prepared set with a refused field must not compile, failing with prepare's own
# diagnostic (case 0, a valid set, must compile).
if(VTR_COMPILE_TESTS)
  foreach(n 0 1 2 3 4)
    add_test(NAME http2_prepared_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../http/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../field-coding/include
      -I${VTR_ROOT}/libraries/core/allocators/include -I${VTR_ROOT}/libraries/core/core/include
      -I${VTR_ROOT}/libraries/core/arena/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/http2_prepared_refused.cpp)
    set_property(TEST http2_prepared_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/http2_prepared_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(http2_prepared_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "a prepared set holds an invalid field")
    endif()
    set_property(TEST http2_prepared_refused_${n} APPEND PROPERTY LABELS build-nothing)
  endforeach()
endif()
