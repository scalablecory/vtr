cmake_minimum_required(VERSION 3.28)
project(vtr-netstack VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME netstack KIND portable DEPS core random coro time buffer pools async-io ethernet ip udp tcp
  SOURCES src/stack.cpp src/stack_frames.cpp src/stack_input.cpp src/stack_protocols.cpp
  src/stack_tcp.cpp src/stack_streams.cpp src/stack_udp.cpp src/stack_ipv6.cpp src/stack_udp6.cpp
  src/stack_tcp6.cpp src/stack_reasm6.cpp)
vtr_test(NAME netstack_test SOURCES tests/netstack_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_ipv4_test SOURCES tests/ipv4_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_ipv6_test SOURCES tests/ipv6_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_tso_test SOURCES tests/tso_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_steering_test SOURCES tests/steering_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_benchmark(NAME netstack_bench SOURCES benchmarks/netstack_bench.cpp DEPS netstack coro)
vtr_fuzz(NAME netstack_input_fuzz SOURCES fuzz/stack_input_fuzz.cpp DEPS netstack coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME netstack_input6_fuzz SOURCES fuzz/stack_input6_fuzz.cpp DEPS netstack coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus6)
vtr_fuzz(NAME netstack_segmentation_fuzz SOURCES fuzz/segmentation_fuzz.cpp DEPS netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus-segmentation)
vtr_fuzz(NAME netstack_steering_fuzz SOURCES fuzz/steering_fuzz.cpp DEPS netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus-steering)
vtr_example(NAME netstack_example SOURCES examples/netstack_example.cpp DEPS netstack RUN FOOTPRINT netstack)

# Pay-for-use per protocol: the example's stack has no connection, reassembly or group
# slots, so none of TCP, reassembly or IGMP is linked; netstack_test's stack has them all
# (the patterns are shown to match).
# TCP's types are in an inline namespace naming its build (ts1_sack1_ecn1_rack1_cubic0
# and so on: decision 0042).
set(netstack_protocol_symbols "stack::on_tcp"
  "vtr::tcp::(ts[01]_sack[01]_ecn[01]_rack[01]_cubic[01]::)?connection::"
  "vtr::tcp::(ts[01]_sack[01]_ecn[01]_rack[01]_cubic[01]::)?send_buffer"
  "stack::on_fragment" "fragment_tracker::" "stack::on_igmp" "stack::send_igmp")
# IPv6 (decision 0043): the example's stack has no IPv6 addresses, so none of it is linked;
# netstack_ipv6_test's has (netstack_ipv6_linked shows the patterns match).
set(netstack_ipv6_symbols "stack::on_ipv6" "stack::on_icmp6" "stack::v6_service"
  "stack::send_ipv6" "stack::on_ra" "stack::on_udp6" "stack::on_tcp6" "stack::v6_on_fragment"
  "stack::send_ipv6_fragments")
if(VTR_BUILD_TESTS AND VTR_BUILD_EXAMPLES AND NOT VTR_FREESTANDING)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  set(forbid "")
  set(require "")
  set(require6 "")
  foreach(s IN LISTS netstack_protocol_symbols)
    list(APPEND forbid --forbid ${s})
    list(APPEND require --require ${s})
  endforeach()
  foreach(s IN LISTS netstack_ipv6_symbols)
    list(APPEND forbid --forbid ${s})
    list(APPEND require6 --require ${s})
  endforeach()
  add_test(NAME netstack_ipv6_linked COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:netstack_ipv6_test> ${require6})
  set_tests_properties(netstack_ipv6_linked PROPERTIES LABELS footprint TIMEOUT 60)
  add_test(NAME netstack_udp_only COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:netstack_example> ${forbid})
  add_test(NAME netstack_all_protocols COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:netstack_test> ${require})
  set_tests_properties(netstack_udp_only netstack_all_protocols PROPERTIES LABELS footprint
    TIMEOUT 60)
endif()
