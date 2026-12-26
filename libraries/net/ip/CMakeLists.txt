cmake_minimum_required(VERSION 3.28)
project(vtr-ip VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ip KIND portable HEADER_ONLY DEPS core time async-io)
vtr_test(NAME ip_test SOURCES tests/ip_test.cpp DEPS ip)
vtr_test(NAME ip_packet_test SOURCES tests/ip_packet_test.cpp tests/ip_reassembler_test.cpp DEPS ip)
vtr_test(NAME ip_pieces_test SOURCES tests/ip_pieces_test.cpp DEPS ip)
vtr_test(NAME ipv6_test SOURCES tests/ipv6_test.cpp DEPS ip)
vtr_test(NAME ip_igmp_test SOURCES tests/ip_igmp_test.cpp DEPS ip)
vtr_fuzz(NAME igmp_query_fuzz SOURCES fuzz/igmp_fuzz.cpp DEPS ip
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/igmp_corpus)
vtr_fuzz(NAME ipv6_packet_fuzz SOURCES fuzz/ipv6_fuzz.cpp DEPS ip
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/ipv6_corpus)
vtr_fuzz(NAME ip_pieces_fuzz SOURCES fuzz/pieces_fuzz.cpp DEPS ip
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/pieces_corpus)
# The usage guide's programs (USAGE.md), their output checked.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TUN device
  vtr_example(NAME ip_ping SOURCES examples/ip_ping.cpp DEPS ip FOOTPRINT ip
    OUTPUT examples/ip_ping.out DRIVER examples/ip_ping.py)
  vtr_example(NAME ip_ping_large SOURCES examples/ip_ping_large.cpp DEPS ip
    OUTPUT examples/ip_ping_large.out DRIVER examples/ip_ping_large.py)
  if(TEST ip_ping_runs) # tools/netns/example_net.py skips them where Linux gives no such network
    set_tests_properties(ip_ping_runs ip_ping_large_runs PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
foreach(example ip_way ip_six ip_pieces)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp DEPS ip
    OUTPUT examples/${example}.out)
endforeach()
vtr_benchmark(NAME ip_bench SOURCES benchmarks/ip_bench.cpp DEPS ip)
vtr_fuzz(NAME ip_checksum_fuzz SOURCES fuzz/checksum_fuzz.cpp DEPS ip CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/checksum_corpus)
