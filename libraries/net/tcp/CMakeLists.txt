cmake_minimum_required(VERSION 3.28)
project(vtr-tcp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

set(tcp_sources src/tcp.cpp src/tcp_input.cpp src/tcp_output.cpp src/tcp_timers.cpp
  src/tcp_recovery.cpp src/receive_buffer.cpp)
vtr_library(NAME tcp KIND portable DEPS core time allocators async-io ip pools random
  SOURCES ${tcp_sources})
# The per-build features (decision 0042), chosen for a build tree: -DVTR_TCP_SACK=0 and so
# on (each 0 or 1; empty, the default, keeps the header's default). They are public
# definitions of vtr::tcp, so the netstack and every composition linking it see the same
# values (the inline namespace makes a mismatch a link error).
foreach(f TIMESTAMPS SACK ECN RACK CUBIC PACING)
  set(VTR_TCP_${f} "" CACHE STRING "TCP feature ${f} for this build tree: 0, 1 or empty (default)")
  if(TARGET vtr_tcp AND NOT VTR_TCP_${f} STREQUAL "")
    target_compile_definitions(vtr_tcp PUBLIC VTR_TCP_${f}=${VTR_TCP_${f}})
  endif()
endforeach()

# The cases, by section (tests/tcp_test.hpp lists which file holds which).
set(tcp_test_sources
  tests/tcp_test_basics.cpp tests/tcp_test_options.cpp tests/tcp_test_sack_rack.cpp
  tests/tcp_test_congestion.cpp tests/tcp_test_acks_timers.cpp tests/tcp_test_pacing.cpp
  tests/tcp_test_rfc9293.cpp tests/tcp_test_peers.cpp tests/tcp_test_reordering.cpp
  tests/tcp_test_ending.cpp tests/tcp_test_packets.cpp tests/tcp_test_held.cpp
  tests/tcp_test_shut_window.cpp tests/tcp_test_send_ring.cpp tests/tcp_test_received.cpp)
vtr_test(NAME tcp_test SOURCES ${tcp_test_sources} DEPS tcp)
vtr_test(NAME tcp_orphan_test SOURCES tests/tcp_orphan_test.cpp DEPS tcp)
# Uploads of 1.9 GB in virtual time; it prints the table of tests/README.md. Minutes of it
# under a sanitizer would show nothing that tcp_test does not.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize")
  vtr_test(NAME tcp_upload_trial SOURCES tests/tcp_upload_trial.cpp DEPS tcp)
endif()
# The same cases against other builds: the library's source compiled into the test with
# other switch values, so neither links vtr::tcp (a case whose feature is out drops out).
# tcp_test_no_timestamps: without timestamps (SACK, ECN, RACK); tcp_test_no_rack: SACK
# without RACK-TLP (RFC 6675 alone); tcp_test_cubic: CUBIC in place of Reno;
# tcp_test_minimal: none of timestamps, SACK, ECN or RACK; tcp_test_pacing: with pacing.
foreach(variant IN ITEMS "no_timestamps:VTR_TCP_TIMESTAMPS=0" "no_rack:VTR_TCP_RACK=0"
                         "cubic:VTR_TCP_CUBIC=1"
                         "minimal:VTR_TCP_TIMESTAMPS=0,VTR_TCP_SACK=0,VTR_TCP_ECN=0"
                         "pacing:VTR_TCP_PACING=1")
  string(REPLACE ":" ";" parts "${variant}")
  list(GET parts 0 suffix)
  list(GET parts 1 defs)
  string(REPLACE "," ";" defs "${defs}")
  vtr_test(NAME tcp_test_${suffix} SOURCES ${tcp_test_sources} ${tcp_sources}
    DEPS core time allocators async-io ip pools random)
  if(TARGET tcp_test_${suffix})
    target_include_directories(tcp_test_${suffix} PRIVATE include)
    target_compile_definitions(tcp_test_${suffix} PRIVATE ${defs})
  endif()
endforeach()
vtr_fuzz(NAME tcp_connection_fuzz SOURCES fuzz/connection_fuzz.cpp DEPS tcp
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# The stateful target in the other builds, on the same corpus (review P9T-7): the
# smallest, CUBIC, and pacing. (Names end in _fuzz, which tools/fuzz/campaign.py looks
# for; its merge only adds to a corpus that several targets share.)
foreach(variant IN ITEMS "minimal:VTR_TCP_TIMESTAMPS=0,VTR_TCP_SACK=0,VTR_TCP_ECN=0"
                         "cubic:VTR_TCP_CUBIC=1" "pacing:VTR_TCP_PACING=1")
  string(REPLACE ":" ";" parts "${variant}")
  list(GET parts 0 suffix)
  list(GET parts 1 defs)
  string(REPLACE "," ";" defs "${defs}")
  vtr_fuzz(NAME tcp_connection_${suffix}_fuzz SOURCES fuzz/connection_fuzz.cpp ${tcp_sources}
    DEPS core time allocators async-io ip pools random CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
  if(TARGET tcp_connection_${suffix}_fuzz)
    target_include_directories(tcp_connection_${suffix}_fuzz PRIVATE include)
    target_compile_definitions(tcp_connection_${suffix}_fuzz PRIVATE ${defs})
  endif()
endforeach()
vtr_fuzz(NAME tcp_packet_fuzz SOURCES fuzz/packet_fuzz.cpp DEPS tcp
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/packet_corpus)
vtr_benchmark(NAME tcp_bench SOURCES benchmarks/tcp_bench.cpp DEPS tcp)
# The usage guide's programs (USAGE.md), their output checked.
vtr_example(NAME tcp_loss SOURCES examples/tcp_loss.cpp DEPS tcp
  FOOTPRINT tcp OUTPUT examples/tcp_loss.out)
vtr_example(NAME tcp_trouble SOURCES examples/tcp_trouble.cpp DEPS tcp
  OUTPUT examples/tcp_trouble.out)
vtr_example(NAME tcp_page SOURCES examples/tcp_page.cpp examples/page_server.hpp
  DEPS tcp ip random OUTPUT examples/tcp_page.out)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TUN device
  vtr_example(NAME tcp_web SOURCES examples/tcp_web.cpp examples/page_server.hpp
    DEPS tcp ip random OUTPUT examples/tcp_web.out DRIVER examples/tcp_web.py)
  if(TEST tcp_web_runs) # tools/netns/example_net.py skips it where Linux gives no such network
    set_tests_properties(tcp_web_runs PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
