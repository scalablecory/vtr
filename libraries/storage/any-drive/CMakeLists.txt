cmake_minimum_required(VERSION 3.28)
project(vtr-any-drive VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# A drive for whichever of the two file systems is on the card. Header-only.
vtr_library(NAME any-drive KIND portable HEADER_ONLY DEPS core coro async-io drive fat exfat)
vtr_test(NAME any_drive_test SOURCES tests/any_drive_test.cpp
  DEPS any-drive partition executor simulation)
vtr_test(NAME any_drive_away_test SOURCES tests/any_drive_away_test.cpp
  DEPS any-drive block sd executor simulation)
vtr_test(NAME any_drive_reader_test SOURCES tests/any_drive_reader_test.cpp
  DEPS any-drive block usb executor simulation)
vtr_example(NAME drive_guests SOURCES examples/drive_guests.cpp
  DEPS any-drive block executor OUTPUT examples/drive_guests.out FOOTPRINT any-drive)
vtr_example(NAME drive_any SOURCES examples/drive_any.cpp
  DEPS any-drive sd executor simulation OUTPUT examples/drive_any.out)
vtr_example(NAME drive_hold SOURCES examples/drive_hold.cpp
  DEPS any-drive block sd executor simulation OUTPUT examples/drive_hold.out)
vtr_example(NAME drive_mixed SOURCES examples/drive_mixed.cpp
  DEPS any-drive block partition executor OUTPUT examples/drive_mixed.out)
vtr_benchmark(NAME any_drive_bench SOURCES benchmarks/any_drive_bench.cpp
  DEPS any-drive block executor)
vtr_fuzz(NAME any_drive_fuzz SOURCES fuzz/any_drive_fuzz.cpp
  DEPS any-drive block partition executor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
