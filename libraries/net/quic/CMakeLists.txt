cmake_minimum_required(VERSION 3.28)
project(vtr-quic VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0059: QUIC v1 (RFC 9000, 9001, 9002, 8999), sans-I/O, over caller storage; the
# TLS handshake plugs in through vtr/quic/tls.hpp. `tls` is used for HKDF-Expand-Label.
vtr_library(NAME quic KIND portable DEPS core crypto tls random time async-io coro buffer pools
  SOURCES src/protection.cpp src/packet.cpp src/frame.cpp src/transport_params.cpp
  src/recovery.cpp src/buffers.cpp src/connection.cpp src/send.cpp src/endpoint.cpp)
vtr_test(NAME quic_protection_test SOURCES tests/protection_test.cpp DEPS quic)
vtr_test(NAME quic_codec_test SOURCES tests/codec_test.cpp DEPS quic)
vtr_test(NAME quic_recovery_test SOURCES tests/recovery_test.cpp DEPS quic)
# Whole handshakes and transfers in virtual time, several seeds of a lossy link; slow in
# debug and sanitizer builds on a loaded machine (load ~36 when this was set).
vtr_test(NAME quic_connection_test SOURCES tests/connection_test.cpp DEPS quic TIMEOUT 900)
vtr_test(NAME quic_misbehaviour_test SOURCES tests/misbehaviour_test.cpp DEPS quic TIMEOUT 600)
vtr_test(NAME quic_endpoint_test SOURCES tests/endpoint_test.cpp DEPS quic)
vtr_test(NAME quic_adapter_test SOURCES tests/adapter_test.cpp DEPS quic executor simulation
  TIMEOUT 600)
vtr_fuzz(NAME quic_packet_fuzz SOURCES fuzz/packet_fuzz.cpp DEPS quic
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME quic_bench SOURCES benchmarks/quic_bench.cpp DEPS quic)
vtr_example(NAME quic_initial SOURCES examples/initial.cpp DEPS quic RUN FOOTPRINT quic)
# Pay-for-use (phase 11, decision 0059): HTTP/1.1 and HTTP/2 servers link no QUIC.
if(VTR_BUILD_TESTS)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  foreach(app http_hello http2_hello)
    if(TARGET ${app})
      add_test(NAME ${app}_no_quic_footprint COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:${app}>
        --forbid "vtr::quic::")
      set_tests_properties(${app}_no_quic_footprint PROPERTIES LABELS footprint TIMEOUT 60)
    endif()
  endforeach()
endif()
