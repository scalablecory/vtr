cmake_minimum_required(VERSION 3.28)
project(vtr-pci VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME pci KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME pci_test SOURCES tests/pci_test.cpp tests/topology_test.cpp tests/pcie_test.cpp
  DEPS pci)
vtr_example(NAME pci_example SOURCES examples/pci_example.cpp DEPS pci RUN FOOTPRINT pci)
vtr_benchmark(NAME pci_bench SOURCES benchmarks/pci_bench.cpp DEPS pci)
vtr_fuzz(NAME pci_config_fuzz SOURCES fuzz/config_fuzz.cpp DEPS pci CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME pci_topology_fuzz SOURCES fuzz/topology_fuzz.cpp DEPS pci
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/topology_corpus)
