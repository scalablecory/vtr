cmake_minimum_required(VERSION 3.28)
project(vtr-pci VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME pci KIND portable HEADER_ONLY)
vtr_test(NAME pci_test SOURCES tests/pci_test.cpp DEPS pci)
