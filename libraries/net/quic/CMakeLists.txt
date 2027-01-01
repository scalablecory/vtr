cmake_minimum_required(VERSION 3.28)
project(vtr-quic VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Decision 0063: QUIC v1 (RFC 9000, 9001, 9002, 8999), sans-I/O, over caller storage; the
# TLS handshake plugs in through vtr/quic/tls.hpp. `tls` is used for HKDF-Expand-Label.
vtr_library(NAME quic KIND portable
  DEPS core allocators crypto tls random time async-io coro buffer pools
  SOURCES src/protection.cpp src/packet.cpp src/frame.cpp src/transport_params.cpp
  src/recovery.cpp src/buffers.cpp src/connection.cpp src/connection_ids.cpp src/closing.cpp
  src/on_demand.cpp src/streams.cpp src/send.cpp src/records.cpp src/endpoint.cpp src/endpoint_check.cpp
  src/endpoint_slots.cpp src/id_table.cpp src/larger_datagrams.cpp src/paths.cpp
  src/shared_packets.cpp)
vtr_test(NAME quic_protection_test SOURCES tests/protection_test.cpp DEPS quic)
vtr_test(NAME quic_codec_test SOURCES tests/codec_test.cpp DEPS quic)
vtr_test(NAME quic_recovery_test SOURCES tests/recovery_test.cpp DEPS quic)
# Whole handshakes and transfers in virtual time, several seeds of a lossy link; slow in
# debug and sanitizer builds on a loaded machine (load ~36 when this was set).
vtr_test(NAME quic_connection_test SOURCES tests/connection_test.cpp DEPS quic TIMEOUT 900)
vtr_test(NAME quic_shared_packets_test SOURCES tests/quic_shared_packets_test.cpp DEPS quic)
vtr_test(NAME quic_misbehaviour_test SOURCES tests/misbehaviour_test.cpp DEPS quic TIMEOUT 600)
vtr_test(NAME quic_endpoint_test SOURCES tests/endpoint_test.cpp DEPS quic)
vtr_test(NAME quic_endpoint_slots_test SOURCES tests/quic_endpoint_slots_test.cpp DEPS quic)
# The endpoint's index of connection IDs alone, also without memory.
vtr_test(NAME quic_id_table_test SOURCES tests/quic_id_table_test.cpp DEPS quic REFUSES_NTH)
vtr_test(NAME quic_endpoint_names_test SOURCES tests/quic_endpoint_names_test.cpp DEPS quic
  REFUSES_NTH)
# Random lives of many clients, against a model that walks over all connections.
vtr_test(NAME quic_endpoint_churn_test SOURCES tests/quic_endpoint_churn_test.cpp
  DEPS quic simulation)
# A peer's stream and flow-control frames, and lost control frames, one behaviour a case.
vtr_test(NAME quic_streams_test SOURCES tests/quic_streams_test.cpp DEPS quic)
# The handshake's edges: keys per level, early and late packets, Retry and Version
# Negotiation, key updates, stateless resets, the anti-deadlock probe.
vtr_test(NAME quic_handshake_test SOURCES tests/quic_handshake_test.cpp DEPS quic)
# Paths: validation datagrams' sizes, what moves the connection, 9.3.3's check of the
# previous path, NO_VIABLE_PATH.
vtr_test(NAME quic_paths_test SOURCES tests/quic_paths_test.cpp DEPS quic)
# The search for larger datagrams, over paths that take less than they say.
vtr_test(NAME quic_larger_datagrams_test SOURCES tests/quic_larger_datagrams_test.cpp DEPS quic
  TIMEOUT 600)
# Timing on the virtual clock: ACKs, RTT samples, losses, the PTO, idle and keep-alive,
# closing.
vtr_test(NAME quic_timing_test SOURCES tests/quic_timing_test.cpp DEPS quic)
# Memory on demand: what a connection holds and when, and its pools without a buffer.
vtr_test(NAME quic_on_demand_test SOURCES tests/quic_on_demand_test.cpp DEPS quic)
# Packets for whose bytes there is no ring: what of them counts, and once.
vtr_test(NAME quic_short_of_rings_test SOURCES tests/quic_short_of_rings_test.cpp DEPS quic)
# Connections that share their rings: who gives way when there is none, and that a crowd is done.
vtr_test(NAME quic_shared_rings_test SOURCES tests/quic_shared_rings_test.cpp DEPS quic)
# The suites above with the connections' memory on demand (harness.hpp's `storage`).
foreach(suite IN ITEMS connection misbehaviour quic_streams quic_handshake quic_paths quic_timing
    endpoint quic_larger_datagrams)
  string(REPLACE "quic_" "" topic ${suite})
  vtr_test(NAME quic_${topic}_on_demand_test SOURCES tests/${suite}_test.cpp DEPS quic TIMEOUT 900)
  if(TARGET quic_${topic}_on_demand_test)
    target_compile_definitions(quic_${topic}_on_demand_test PRIVATE VTR_QUIC_TEST_ON_DEMAND)
  endif()
endforeach()
# QUIC over the TLS library's handshake (tls_adapter.hpp, RFC 9001), with the TLS tests'
# certificates.
vtr_test(NAME quic_tls_test SOURCES tests/tls_test.cpp DEPS quic random TIMEOUT 900)
if(TARGET quic_tls_test)
  target_compile_definitions(quic_tls_test PRIVATE
    VTR_TLS_VECTORS="${VTR_ROOT}/libraries/security/tls/tests/vectors")
endif()
vtr_test(NAME quic_adapter_test SOURCES tests/adapter_test.cpp DEPS quic executor simulation
  TIMEOUT 600)
# Larger datagrams over the kernel's sockets, and over a link that refuses them.
vtr_test(NAME quic_small_link_test SOURCES tests/quic_small_link_test.cpp
  DEPS quic uring executor pools random LABELS uring)
# What the driver keeps of what came while it worked.
vtr_test(NAME quic_backlog_test SOURCES tests/quic_backlog_test.cpp DEPS quic)
# Which connection of many the driver runs, and when, on the simulator.
vtr_test(NAME quic_turns_test SOURCES tests/quic_turns_test.cpp DEPS quic executor simulation)
# The same over a socket whose sends cost less together, and what only that has.
vtr_test(NAME quic_turns_together_test SOURCES tests/quic_turns_test.cpp
  DEPS quic executor simulation)
vtr_test(NAME quic_together_test SOURCES tests/quic_together_test.cpp
  DEPS quic executor simulation)
# Connections that wait for a round of the ready tasks, over each kind of socket (hall.hpp).
foreach(kind IN ITEMS rounds rounds_together rounds_plain)
  vtr_test(NAME quic_${kind}_test SOURCES tests/quic_rounds_test.cpp
    DEPS quic executor simulation)
endforeach()
if(TARGET quic_together_test)
  target_compile_definitions(quic_rounds_together_test PRIVATE TURNS_TOGETHER=1)
  target_compile_definitions(quic_rounds_plain_test PRIVATE TURNS_WITHOUT_BACKLOG=1)
  target_compile_definitions(quic_turns_together_test PRIVATE TURNS_TOGETHER=1)
  target_compile_definitions(quic_together_test PRIVATE TURNS_TOGETHER=1)
endif()
if(TARGET quic_adapter_test) # the TLS examples' credentials, for the real handshake
  target_include_directories(quic_adapter_test PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
endif()
vtr_fuzz(NAME quic_packet_fuzz SOURCES fuzz/packet_fuzz.cpp DEPS quic
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# 1-RTT packets into an established connection, over the in-memory harness.
vtr_fuzz(NAME quic_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS quic
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/connection_corpus)
# The same packets and writes for memory on demand and for fixed storage.
vtr_fuzz(NAME quic_on_demand_fuzz SOURCES fuzz/on_demand_fuzz.cpp DEPS quic testing
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/on_demand_corpus)
vtr_benchmark(NAME quic_bench SOURCES benchmarks/quic_bench.cpp DEPS quic)
# One datagram's cost by the number of connections a server holds (10 to 50,000; 2 GB).
vtr_benchmark(NAME quic_many_bench SOURCES benchmarks/quic_many_bench.cpp DEPS quic testing)
vtr_example(NAME quic_initial SOURCES examples/initial.cpp DEPS quic OUTPUT examples/initial.out
  FOOTPRINT quic)
# The guide's first program: a question over QUIC on io_uring, and a refused server name.
vtr_example(NAME quic_first SOURCES examples/quic_first.cpp examples/thermometer.hpp
  DEPS quic uring executor pools random-linux OUTPUT examples/quic_first.out)
if(TARGET quic_first)
  target_include_directories(quic_first PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
endif()
# The guide's test: the same two applications over the test harness's lossy link.
vtr_example(NAME quic_thermometer_test SOURCES examples/quic_thermometer_test.cpp
  examples/thermometer.hpp DEPS quic
  OUTPUT examples/quic_thermometer_test.out)
# HTTP/0.9 over QUIC with the TLS library's handshake on io_uring UDP sockets; the run is
# hermetic (--self-test: server and client in one process on loopback).
vtr_example(NAME quic_hq SOURCES examples/hq.cpp DEPS quic uring executor random-linux
  OUTPUT examples/hq.out ARGS --self-test)
if(TARGET quic_hq)
  target_include_directories(quic_hq PRIVATE ${VTR_ROOT}/libraries/security/tls/examples)
  if(VTR_BUILD_TESTS)
    # aioquic (an independent QUIC and TLS implementation) against both sides; exit 77, a
    # skip, without it (VTR_AIOQUIC_PYTHON, or ~/.local/opt/aioquic-*/bin/python).
    # The script runs quic_hq itself: through the emulator in a cross build (linux-aarch64).
    add_test(NAME quic_interop COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/interop_test.py ${CMAKE_CROSSCOMPILING_EMULATOR}
      $<TARGET_FILE:quic_hq>)
    # quic_hq runs on io_uring, which qemu-user lacks: labelled uring, so linux-aarch64
    # leaves it out (tools/ci/run.py).
    set_tests_properties(quic_interop PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77
      LABELS "uring;build-target:quic_hq")
    # h3spec's QUIC group (decision 0220) against quic_hq's server; exit 77, a skip, without
    # the pinned binary (tools/interop/fetch-h3spec.sh). x86-64 only: the binary is.
    if(NOT CMAKE_CROSSCOMPILING)
      add_test(NAME quic_h3spec COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/interop/h3spec.py quic quic-hq $<TARGET_FILE:quic_hq>)
      set_tests_properties(quic_h3spec PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77
        LABELS "uring;build-target:quic_hq")
      # The QUIC interop runner (decision 0221): each case with quic_hq's server against
      # each peer's client, one test a case, in the last line's interop-runner stage alone
      # (tools/ci/run.py), one at a time (the runner's containers have fixed names); exit
      # 77, a skip, without the runner, its images or Docker
      # (tools/interop/fetch-interop-runner.sh). A case's findings are
      # tools/interop/interop_runner.py's FINDINGS. The cases are runner_cases.txt's `quic`
      # ones; that file says why the others are not here.
      set(quic_runner_list ${VTR_ROOT}/tools/interop/qns/runner_cases.txt)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${quic_runner_list})
      file(STRINGS ${quic_runner_list} quic_runner_cases REGEX "^case [a-z0-9-]+ quic$")
      foreach(peer quic-go ngtcp2)
        foreach(line ${quic_runner_cases})
          string(REGEX MATCH "^case ([a-z0-9-]+) quic$" _ "${line}")
          set(case ${CMAKE_MATCH_1})
          string(REPLACE "-" "_" test_name "quic_runner_${peer}_${case}")
          add_test(NAME ${test_name} COMMAND ${Python3_EXECUTABLE}
            ${VTR_ROOT}/tools/interop/interop_runner.py ${case} ${peer} $<TARGET_FILE:quic_hq>)
          set_tests_properties(${test_name} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77
            RESOURCE_LOCK quic_interop_runner
            LABELS "interop-runner;uring;build-target:quic_hq")
        endforeach()
      endforeach()
    endif()
  endif()
endif()
# Pay-for-use (phase 11, decision 0063): HTTP/1.1 and HTTP/2 servers link no QUIC.
if(VTR_BUILD_TESTS)
  foreach(app http_hello http2_hello)
    if(TARGET ${app})
      add_test(NAME ${app}_no_quic_footprint COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:${app}>
        --forbid "vtr::quic::")
      set_tests_properties(${app}_no_quic_footprint PROPERTIES
        LABELS "footprint;build-target:${app}" TIMEOUT 60)
    endif()
  endforeach()
endif()
