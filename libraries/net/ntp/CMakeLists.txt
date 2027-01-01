cmake_minimum_required(VERSION 3.28)
project(vtr-ntp VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME ntp KIND portable HEADER_ONLY
            DEPS core random allocators coro time async-io pools timebase fmath linalg estimation)
vtr_test(NAME ntp_test SOURCES tests/ntp_test.cpp DEPS ntp executor simulation TIMEOUT 300)
vtr_test(NAME ntp_full_test SOURCES tests/ntp_full_test.cpp DEPS ntp clocksim executor simulation
         TIMEOUT 900)
vtr_test(NAME ntp_full_client_test SOURCES tests/ntp_full_client_test.cpp
         DEPS ntp executor simulation TIMEOUT 300)
vtr_test(NAME ntp_burst_test SOURCES tests/ntp_burst_test.cpp
         DEPS ntp clocksim netstack executor simulation TIMEOUT 300)
vtr_test(NAME ntp_full_card_test SOURCES tests/ntp_full_card_test.cpp
         DEPS ntp netstack executor simulation)
vtr_test(NAME ntp_late_test SOURCES tests/ntp_late_test.cpp DEPS ntp clocksim TIMEOUT 300)
vtr_fuzz(NAME ntp_packet_fuzz SOURCES fuzz/packet_fuzz.cpp DEPS ntp CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME ntp_example SOURCES examples/ntp_example.cpp DEPS ntp
  OUTPUT examples/ntp_example.out FOOTPRINT ntp)
# The usage guide's examples (USAGE.md). The first one asks real sockets, in a network
# namespace of its own with three small servers: no packet leaves the machine.
vtr_example(NAME ntp_first SOURCES examples/ntp_first.cpp examples/time_servers.py
  DEPS ntp uring executor pools random-linux
  OUTPUT examples/ntp_first.out DRIVER examples/ntp_first.py)
vtr_example(NAME ntp_keep SOURCES examples/ntp_keep.cpp examples/office.hpp
  DEPS ntp netstack executor simulation pools OUTPUT examples/ntp_keep.out)
vtr_example(NAME ntp_serve SOURCES examples/ntp_serve.cpp examples/office.hpp
  DEPS ntp netstack executor simulation pools OUTPUT examples/ntp_serve.out)
# Pay-for-use (phase 13): an SNTP composition (the example: client and server) carries
# none of the full client's filter, selection or discipline, nor interleaved mode.
if(TARGET ntp_example)
  add_test(NAME ntp_sntp_footprint COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py
    check $<TARGET_FILE:ntp_example> --forbid "clock_discipline" --forbid "clock_filter"
    --forbid "select_sources" --forbid "vtr::ntp::engine" --forbid "vtr::estimation::"
    --forbid "vtr::linalg::" --forbid "xleave" --forbid "transmitted" --require "vtr::ntp::")
  set_tests_properties(ntp_sntp_footprint PROPERTIES
    LABELS "footprint;build-target:ntp_example" TIMEOUT 60)
endif()
vtr_benchmark(NAME ntp_bench SOURCES benchmarks/ntp_bench.cpp DEPS ntp)
