cmake_minimum_required(VERSION 3.28)
project(vtr-pci VERSION 0.4.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME pci KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME pci_test SOURCES tests/pci_test.cpp tests/topology_test.cpp tests/pcie_test.cpp
  tests/pci_host_test.cpp tests/pci_kind_test.cpp tests/pci_reset_test.cpp DEPS pci)
vtr_example(NAME pci_list SOURCES examples/pci_list.cpp DEPS pci
  OUTPUT examples/pci_list.out ARGS ${CMAKE_CURRENT_SOURCE_DIR}/examples/q35.txt FOOTPRINT pci)
vtr_example(NAME pci_assign SOURCES examples/pci_assign.cpp DEPS pci
  OUTPUT examples/pci_assign.out)
vtr_example(NAME pci_start SOURCES examples/pci_start.cpp DEPS pci
  OUTPUT examples/pci_start.out)
vtr_example(NAME pci_reset SOURCES examples/pci_reset.cpp DEPS pci
  OUTPUT examples/pci_reset.out)
vtr_example(NAME pci_image SOURCES examples/pci_image.cpp DEPS pci BOARD aarch64)
vtr_benchmark(NAME pci_bench SOURCES benchmarks/pci_bench.cpp DEPS pci)
vtr_fuzz(NAME pci_config_fuzz SOURCES fuzz/config_fuzz.cpp DEPS pci CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME pci_topology_fuzz SOURCES fuzz/topology_fuzz.cpp DEPS pci
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/topology_corpus)
