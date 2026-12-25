cmake_minimum_required(VERSION 3.28)
project(vtr-drive VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A medium with its volume, for any file system (decision 0245). Header-only. `fat` depends on it
# for <vtr/fat/drive.hpp>, so what needs a file system is tested there, with testing/station.hpp.
vtr_library(NAME drive KIND portable HEADER_ONLY
  DEPS core allocators buffer charconv coro async-io partition)
vtr_test(NAME drive_test SOURCES tests/drive_test.cpp DEPS drive block)
