cmake_minimum_required(VERSION 3.28)
project(vtr-udp VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME udp KIND portable HEADER_ONLY DEPS ip)
vtr_test(NAME udp_test SOURCES tests/udp_test.cpp tests/udp_packet_test.cpp DEPS udp)
vtr_fuzz(NAME udp_datagram_fuzz SOURCES fuzz/datagram_fuzz.cpp DEPS udp
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# The usage guide's programs (USAGE.md), their output checked.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux") # a TUN device
  vtr_example(NAME udp_report SOURCES examples/udp_report.cpp DEPS udp FOOTPRINT udp
    OUTPUT examples/udp_report.out DRIVER examples/udp_report.py)
  if(TEST udp_report_runs) # tools/netns/example_net.py skips it where Linux gives no such network
    set_tests_properties(udp_report_runs PROPERTIES SKIP_RETURN_CODE 77)
  endif()
endif()
vtr_example(NAME udp_answer SOURCES examples/udp_answer.cpp DEPS udp
  OUTPUT examples/udp_answer.out)
vtr_example(NAME udp_in_place SOURCES examples/udp_in_place.cpp DEPS udp
  OUTPUT examples/udp_in_place.out)
vtr_benchmark(NAME udp_bench SOURCES benchmarks/udp_bench.cpp DEPS udp)
