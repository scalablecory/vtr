cmake_minimum_required(VERSION 3.28)
project(vtr-virtio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME virtio KIND driver HEADER_ONLY DEPS core buffer pools async-io pci)
vtr_test(NAME virtio_test SOURCES tests/virtio_test.cpp DEPS virtio)
