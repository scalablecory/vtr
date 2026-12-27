cmake_minimum_required(VERSION 3.28)
project(vtr-neighbors VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME neighbors KIND portable HEADER_ONLY
  DEPS core coro time buffer pools allocators random async-io executor sync dns mdns network)
vtr_test(NAME neighbors_test SOURCES tests/neighbors_names.cpp tests/neighbors_contract.cpp
  DEPS neighbors network-testing TIMEOUT 60)
vtr_test(NAME neighbors_services_test
  SOURCES tests/neighbors_services.cpp tests/neighbors_book.cpp tests/neighbors_connect.cpp
          tests/neighbors_ears.cpp tests/neighbors_model.cpp
  DEPS neighbors network-testing web-client TIMEOUT 60)
vtr_test(NAME neighbors_memory_test SOURCES tests/neighbors_memory_test.cpp DEPS neighbors
  REFUSES_NTH)
vtr_fuzz(NAME neighbors_services_fuzz SOURCES fuzz/services_fuzz.cpp DEPS neighbors
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
# Its printer is at the other end of a cable in a namespace: on Linux alone.
set(printers_output OUTPUT examples/printers.out DRIVER examples/printers.py)
if(WIN32)
  set(printers_output "")
endif()
vtr_example(NAME printers SOURCES examples/printers.cpp examples/printers.hpp
  DEPS neighbors net-system ${printers_output})
vtr_example(NAME printers_test SOURCES examples/printers_test.cpp examples/printers.hpp
  DEPS neighbors network-testing OUTPUT examples/printers_test.out)
vtr_example(NAME coffee_status SOURCES examples/coffee_status.cpp
  DEPS neighbors network-testing web-client OUTPUT examples/coffee_status.out)
vtr_example(NAME printer_evening SOURCES examples/printer_evening.cpp
  DEPS neighbors network-testing OUTPUT examples/printer_evening.out)
vtr_example(NAME coffee_at_home SOURCES examples/coffee_at_home.cpp DEPS neighbors network-testing
  OUTPUT examples/coffee_at_home.out FOOTPRINT neighbors)
vtr_benchmark(NAME neighbors_bench SOURCES benchmarks/neighbors_bench.cpp
  DEPS neighbors network-testing)
