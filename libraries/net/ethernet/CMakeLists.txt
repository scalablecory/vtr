cmake_minimum_required(VERSION 3.28)
project(vtr-ethernet VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ethernet KIND portable HEADER_ONLY DEPS core time async-io ip)
vtr_test(NAME ethernet_test SOURCES tests/ethernet_test.cpp tests/ethernet_resolver_test.cpp
  DEPS ethernet)
vtr_fuzz(NAME ethernet_frame_fuzz SOURCES fuzz/frame_fuzz.cpp DEPS ethernet
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# The usage guide's programs (USAGE.md), their output checked.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TAP device
  vtr_example(NAME ethernet_who_has SOURCES examples/ethernet_who_has.cpp DEPS ethernet
    FOOTPRINT ethernet OUTPUT examples/ethernet_who_has.out DRIVER examples/ethernet_who_has.py)
  vtr_example(NAME ethernet_ping SOURCES examples/ethernet_ping.cpp DEPS ethernet
    OUTPUT examples/ethernet_ping.out DRIVER examples/ethernet_ping.py)
  foreach(test ethernet_who_has_runs ethernet_ping_runs)
    if(TEST ${test}) # skipped by tools/netns/example_net.py where it cannot run
      set_tests_properties(${test} PROPERTIES SKIP_RETURN_CODE 77)
    endif()
  endforeach()
endif()
foreach(example ethernet_send ethernet_watch)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp DEPS ethernet
    OUTPUT examples/${example}.out)
endforeach()
vtr_example(NAME ethernet_report SOURCES examples/ethernet_report.cpp DEPS ethernet udp
  OUTPUT examples/ethernet_report.out)
vtr_benchmark(NAME ethernet_bench SOURCES benchmarks/ethernet_bench.cpp DEPS ethernet)
