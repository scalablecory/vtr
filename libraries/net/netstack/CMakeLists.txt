cmake_minimum_required(VERSION 3.28)
project(vtr-netstack VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

set(netstack_sources src/stack.cpp src/stack_frames.cpp src/stack_input.cpp
  src/stack_protocols.cpp src/stack_igmp.cpp src/stack_tcp.cpp src/stack_streams.cpp src/stack_udp.cpp
  src/stack_ipv6.cpp src/stack_nd6.cpp src/stack_mld6.cpp src/stack_output6.cpp
  src/stack_udp6.cpp src/stack_tcp6.cpp src/stack_reasm6.cpp src/stack_echo.cpp
  src/stack_readdress.cpp src/stack_readdress6.cpp src/stack_end_connections.cpp
  src/stack_ask_routers.cpp src/stack_changes.cpp src/known_frame.cpp
  src/stack_connect_from.cpp src/stack_tables.cpp src/bit_tree.cpp src/port_index.cpp)
vtr_library(NAME netstack KIND portable DEPS core random coro time buffer pools allocators async-io ethernet ip udp tcp
  SOURCES ${netstack_sources})
vtr_test(NAME netstack_test SOURCES tests/netstack_test.cpp tests/netstack_owned_test.cpp
  tests/netstack_watch_test.cpp tests/netstack_changed_test.cpp tests/netstack_shut_window_test.cpp
  DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_orphan_test SOURCES tests/netstack_orphan_test.cpp
  DEPS netstack executor simulation)
vtr_test(NAME netstack_levels_test SOURCES tests/netstack_levels_test.cpp
  DEPS netstack executor simulation)
vtr_test(NAME netstack_full_card_test SOURCES tests/netstack_full_card_test.cpp
  DEPS netstack executor simulation)
vtr_test(NAME netstack_unpinged_test SOURCES tests/netstack_unpinged_test.cpp
  tests/netstack_unpinged6_test.cpp DEPS netstack executor simulation)
set(netstack_ipv4_test_sources tests/ipv4_test_udp.cpp tests/ipv4_test_icmp.cpp
  tests/ipv4_test_pmtu.cpp tests/ipv4_test_tcp.cpp tests/ipv4_test_config.cpp
  tests/netstack_arp_test.cpp tests/netstack_igmp_test.cpp tests/netstack_tables_test.cpp
  tests/netstack_buffers_test.cpp tests/netstack_listener_test.cpp
  tests/netstack_readdress_test.cpp tests/netstack_room_test.cpp)
set(netstack_ipv6_test_sources tests/ipv6_test_nd.cpp tests/ipv6_test_slaac.cpp
  tests/ipv6_test_mld.cpp tests/ipv6_test_udp.cpp tests/ipv6_test_tcp.cpp
  tests/ipv6_test_icmp.cpp tests/ipv6_test_groups.cpp tests/netstack_ipv6_room_test.cpp
  tests/netstack_ipv6_readdress_test.cpp tests/netstack_ask_routers_test.cpp)
vtr_test(NAME netstack_ipv4_test SOURCES ${netstack_ipv4_test_sources} DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_ipv6_test SOURCES ${netstack_ipv6_test_sources} DEPS netstack executor simulation TIMEOUT 300)
# The stack in a non-default TCP build (decision 0042; review P9R-11): no timestamps, SACK,
# ECN or RACK, and CUBIC. The netstack's and tcp's sources are compiled into the tests
# with those switches, so neither links vtr::netstack or vtr::tcp; the IPv4 and IPv6 cases
# run as in the default build (those of a feature drop out with it).
foreach(t IN ITEMS ipv4 ipv6)
  vtr_test(NAME netstack_${t}_test_minimal_cubic SOURCES ${netstack_${t}_test_sources}
    ${netstack_sources}
    ${VTR_ROOT}/libraries/net/tcp/src/tcp.cpp ${VTR_ROOT}/libraries/net/tcp/src/tcp_input.cpp
    ${VTR_ROOT}/libraries/net/tcp/src/tcp_output.cpp ${VTR_ROOT}/libraries/net/tcp/src/tcp_timers.cpp
    ${VTR_ROOT}/libraries/net/tcp/src/tcp_recovery.cpp
    DEPS core random coro time buffer pools allocators async-io ethernet ip udp executor simulation TIMEOUT 300)
  if(TARGET netstack_${t}_test_minimal_cubic)
    target_include_directories(netstack_${t}_test_minimal_cubic PRIVATE include
      ${VTR_ROOT}/libraries/net/tcp/include)
    target_compile_definitions(netstack_${t}_test_minimal_cubic PRIVATE VTR_TCP_TIMESTAMPS=0
      VTR_TCP_SACK=0 VTR_TCP_ECN=0 VTR_TCP_CUBIC=1)
  endif()
endforeach()
vtr_test(NAME netstack_tso_test SOURCES tests/tso_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_steering_test SOURCES tests/steering_test.cpp DEPS netstack executor simulation TIMEOUT 300)
vtr_test(NAME netstack_receive_spread_test SOURCES tests/netstack_receive_spread_test.cpp
  DEPS netstack)
vtr_test(NAME netstack_connect_from_test SOURCES tests/netstack_connect_from_test.cpp
  DEPS netstack executor simulation)
vtr_test(NAME netstack_udp_memory_test SOURCES tests/netstack_udp_memory_test.cpp
  DEPS netstack executor simulation)
if(TARGET netstack_udp_memory_test) # its pages come from the test, under a limit
  set_target_properties(netstack_udp_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(netstack_udp_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_test(NAME netstack_known_frame_test SOURCES tests/netstack_known_frame_test.cpp
  DEPS netstack executor simulation)
vtr_benchmark(NAME netstack_bench SOURCES benchmarks/netstack_bench.cpp DEPS netstack coro)
vtr_fuzz(NAME netstack_input_fuzz SOURCES fuzz/stack_input_fuzz.cpp DEPS netstack coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME netstack_input6_fuzz SOURCES fuzz/stack_input6_fuzz.cpp DEPS netstack coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus6)
vtr_fuzz(NAME netstack_segmentation_fuzz SOURCES fuzz/segmentation_fuzz.cpp DEPS netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus-segmentation)
vtr_fuzz(NAME netstack_steering_fuzz SOURCES fuzz/steering_fuzz.cpp DEPS netstack
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus-steering)
vtr_fuzz(NAME netstack_known_frame_fuzz SOURCES fuzz/known_frame_fuzz.cpp DEPS netstack executor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus-known-frame)
vtr_example(NAME netstack_example SOURCES examples/netstack_example.cpp DEPS netstack
  OUTPUT examples/netstack_example.out FOOTPRINT netstack)
vtr_example(NAME netstack_first SOURCES examples/netstack_first.cpp
  DEPS netstack executor simulation OUTPUT examples/netstack_first.out)
vtr_example(NAME netstack_sensor SOURCES examples/netstack_sensor.cpp
  DEPS netstack executor simulation random-system OUTPUT examples/netstack_sensor.out)
vtr_example(NAME netstack_trouble SOURCES examples/netstack_trouble.cpp
  DEPS netstack executor simulation OUTPUT examples/netstack_trouble.out)

# Pay-for-use per protocol: the example's stack has no connection or reassembly slots, so
# none of TCP or reassembly is linked; netstack_test's stack has them all (the patterns are
# shown to match).
# TCP's types are in an inline namespace naming its build (ts1_sack1_ecn1_rack1_cubic0_pace0
# and so on: decision 0042).
set(netstack_protocol_symbols "stack::on_tcp"
  "vtr::tcp::(ts[01]_sack[01]_ecn[01]_rack[01]_cubic[01]_pace[01]::)?connection::"
  "vtr::tcp::(ts[01]_sack[01]_ecn[01]_rack[01]_cubic[01]_pace[01]::)?send_buffer"
  "stack::on_fragment" "fragment_tracker::")
# Echo requests (stack::ping) and IGMP (stack::join_group): linked only by a composition
# that pings or joins an IPv4 group; the example does neither, netstack_ipv4_test does both
# (netstack_echo_linked shows the patterns match). Compositions gate on the IGMP names too.
set(netstack_igmp_symbols "stack::on_igmp" "stack::igmp_send" "stack::igmp_service")
set_property(GLOBAL PROPERTY VTR_NETSTACK_IGMP_SYMBOLS ${netstack_igmp_symbols})
set(netstack_ping_symbols "stack::send_echo" "stack::ping_awaiter::" "echo_code::")
set(netstack_echo_symbols ${netstack_ping_symbols} ${netstack_igmp_symbols})
# IPv6 (decision 0043): the example's stack has no IPv6 addresses, so none of it is linked;
# netstack_ipv6_test's has (netstack_ipv6_linked shows the patterns match).
set(netstack_ipv6_symbols "stack::on_ipv6" "stack::on_icmp6" "stack::v6_service"
  "stack::send_ipv6" "stack::on_ra" "stack::on_udp6" "stack::on_tcp6" "stack::v6_on_fragment"
  "stack::send_ipv6_fragments" "stack::lay_out_v6")
# Compositions gate on the same list (examples/web-app's M1 images: IPv4 with TCP, P9R-12),
# with the TCP-over-IPv6 and ICMPv6 names an IPv4 stack with TCP must not link either
# (each one linked out of line in an optimized build too: netstack_ipv6_linked requires
# them, so make_cookie6, which clang inlines, is not among them).
set_property(GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS ${netstack_ipv6_symbols}
  "stack::find_conn6" "stack::send_cookie6" "stack::accept_cookie6"
  "stack::tcp6_" "stack::udp6_" "vtr::ip::v6::" "vtr::ip::icmp6::")
if(VTR_BUILD_TESTS AND VTR_BUILD_EXAMPLES AND NOT VTR_FREESTANDING
   AND NOT WIN32) # a Windows program has no symbol table
  set(forbid "")
  set(require "")
  set(require6 "")
  foreach(s IN LISTS netstack_protocol_symbols)
    list(APPEND forbid --forbid ${s})
    list(APPEND require --require ${s})
  endforeach()
  set(require_echo "")
  foreach(s IN LISTS netstack_echo_symbols)
    list(APPEND forbid --forbid ${s})
    list(APPEND require_echo --require ${s})
  endforeach()
  # A program that never pings: ICMP errors reach its sockets (netstack_unpinged_test), and
  # it links none of the ping's code.
  set(forbid_ping "")
  foreach(s IN LISTS netstack_ping_symbols)
    list(APPEND forbid_ping --forbid ${s})
  endforeach()
  add_test(NAME netstack_unpinged_linked COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:netstack_unpinged_test>
    ${forbid_ping})
  set_tests_properties(netstack_unpinged_linked PROPERTIES LABELS footprint TIMEOUT 60)
  _vtr_build_target(netstack_unpinged_linked netstack_unpinged_test)
  add_test(NAME netstack_echo_linked COMMAND ${Python3_EXECUTABLE}
    ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:netstack_ipv4_test>
    ${require_echo})
  set_tests_properties(netstack_echo_linked PROPERTIES LABELS footprint TIMEOUT 60)
  get_property(all_ipv6_symbols GLOBAL PROPERTY VTR_NETSTACK_IPV6_SYMBOLS)
  foreach(s IN LISTS all_ipv6_symbols)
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
  _vtr_build_target(netstack_echo_linked netstack_ipv4_test)
  _vtr_build_target(netstack_ipv6_linked netstack_ipv6_test)
  _vtr_build_target(netstack_udp_only netstack_example)
  _vtr_build_target(netstack_all_protocols netstack_test)
endif()
