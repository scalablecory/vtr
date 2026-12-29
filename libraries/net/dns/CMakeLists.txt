cmake_minimum_required(VERSION 3.28)
project(vtr-dns VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME dns KIND portable HEADER_ONLY DEPS core random allocators coro time async-io pools)
vtr_test(NAME dns_test SOURCES tests/dns_test.cpp DEPS dns netstack executor simulation TIMEOUT 300)
vtr_test(NAME dns_exhaustion_test SOURCES tests/dns_exhaustion_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_sweep_test SOURCES tests/dns_sweep_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_failures_test SOURCES tests/dns_failures_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_late_test SOURCES tests/dns_late_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_order_test SOURCES tests/dns_order_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_rule_test SOURCES tests/dns_rule_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_shared_ports_test SOURCES tests/dns_shared_ports_test.cpp
  DEPS dns executor simulation)
vtr_test(NAME dns_crowd_test
  SOURCES tests/dns_crowd_test.cpp tests/dns_crowd_ports_test.cpp
          tests/dns_crowd_model_test.cpp
  DEPS dns executor simulation)
vtr_test(NAME dns_crowd_memory_test SOURCES tests/dns_crowd_memory_test.cpp
  DEPS dns executor simulation)
if(TARGET dns_crowd_memory_test) # its pages come from the test (refusing_pages.hpp)
  set_target_properties(dns_crowd_memory_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(dns_crowd_memory_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
vtr_test(NAME dns_edns_test SOURCES tests/dns_edns_test.cpp DEPS dns executor simulation)
vtr_test(NAME dns_question_stream_test
  SOURCES tests/dns_question_stream_test.cpp tests/dns_question_stream_model_test.cpp DEPS dns)
vtr_test(NAME dns_pace_test SOURCES tests/dns_pace_test.cpp
  DEPS dns executor simulation)
vtr_test(NAME dns_words_test SOURCES tests/dns_words_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_hosts_test SOURCES tests/dns_hosts_test.cpp DEPS dns)
# It replaces operator new, which ThreadSanitizer's runtime defines too: it does not link there.
if(NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
  vtr_test(NAME dns_hosts_table_test SOURCES tests/dns_hosts_table_test.cpp DEPS dns)
endif()
vtr_test(NAME dns_connect_test SOURCES tests/dns_connect_test.cpp
  DEPS dns netstack executor simulation)
vtr_test(NAME dns_connect_dual_test SOURCES tests/dns_connect_dual_test.cpp
  DEPS dns netstack executor simulation)
# What a program without throw-trace's capture pays for the race's children, as linux-gcc and
# linux-clang build them: dns_connect_dual_test's lookup and attempt frames against
# tests/frames.json (no async frame header, decision 0107 item 1).
set(dns_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(dns_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(dns_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND dns_frames_key AND TARGET dns_connect_dual_test)
  add_test(NAME dns_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py check
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:dns_connect_dual_test>
    ${dns_frames_key})
  set_tests_properties(dns_frames PROPERTIES LABELS "build-target:dns_connect_dual_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
# The race's children with throw-trace's capture linked: what their exceptions' records hold.
vtr_test(NAME dns_connect_trace_test SOURCES tests/dns_connect_trace_test.cpp
  DEPS dns netstack executor simulation throw-trace)
if(TARGET dns_connect_trace_test)
  target_link_libraries(dns_connect_trace_test PRIVATE vtr::throw-trace-capture)
endif()
vtr_test(NAME dns_resolv_conf_test SOURCES tests/dns_resolv_conf_test.cpp DEPS dns)
vtr_test(NAME dns_search_test SOURCES tests/dns_search_test.cpp DEPS dns)
vtr_test(NAME dns_happy_eyeballs_test SOURCES tests/dns_happy_eyeballs_test.cpp DEPS dns)
vtr_fuzz(NAME dns_message_fuzz SOURCES fuzz/message_fuzz.cpp DEPS dns CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME dns_question_stream_fuzz SOURCES fuzz/question_stream_fuzz.cpp DEPS dns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/question_stream_corpus)
vtr_fuzz(NAME dns_resolv_conf_fuzz SOURCES fuzz/resolv_conf_fuzz.cpp DEPS dns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/resolv_conf_corpus)
vtr_fuzz(NAME dns_hosts_fuzz SOURCES fuzz/hosts_fuzz.cpp DEPS dns
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/hosts_corpus)
vtr_example(NAME dns_example SOURCES examples/dns_example.cpp DEPS dns
  OUTPUT examples/dns_example.out FOOTPRINT dns)
# The examples over kernel sockets run in a network namespace of their own, with a small DNS
# server: no query leaves the machine.
vtr_example(NAME dns_first SOURCES examples/dns_first.cpp examples/small_network.py
  DEPS dns uring executor pools random-linux
  OUTPUT examples/dns_first.out DRIVER examples/dns_first.py)
vtr_example(NAME dns_banner SOURCES examples/dns_banner.cpp
  DEPS dns uring executor pools random-linux
  OUTPUT examples/dns_banner.out DRIVER examples/dns_banner.py)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(dns_cost_output "")
if(NOT CMAKE_CXX_FLAGS AND dns_frames_key STREQUAL "GNU-Debug")
  set(dns_cost_output OUTPUT examples/dns_cost.gcc.out DRIVER examples/dns_cost.py)
elseif(NOT CMAKE_CXX_FLAGS AND dns_frames_key STREQUAL "Clang-RelWithDebInfo")
  set(dns_cost_output OUTPUT examples/dns_cost.clang.out DRIVER examples/dns_cost.py)
endif()
vtr_example(NAME dns_cost SOURCES examples/dns_cost.cpp
  DEPS dns uring executor pools random-linux ${dns_cost_output})
vtr_example(NAME dns_both SOURCES examples/dns_both.cpp examples/test_network.hpp
  DEPS dns netstack executor simulation OUTPUT examples/dns_both.out)
vtr_example(NAME dns_trouble SOURCES examples/dns_trouble.cpp examples/test_network.hpp
  DEPS dns netstack executor simulation OUTPUT examples/dns_trouble.out)
vtr_example(NAME dns_app_test SOURCES examples/dns_app_test.cpp examples/test_network.hpp
  DEPS dns netstack executor simulation OUTPUT examples/dns_app_test.out)
vtr_benchmark(NAME dns_bench SOURCES benchmarks/dns_bench.cpp DEPS dns)
