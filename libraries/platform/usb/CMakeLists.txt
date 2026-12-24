cmake_minimum_required(VERSION 3.28)
project(vtr-usb VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# USB host core (phase 13b, decision 0070): descriptors, the host-controller concept and
# its transfer queue, enumeration, and the CDC-ECM class driver. Header-only; the
# controllers are drivers (hal/dwc2).
vtr_library(NAME usb KIND portable HEADER_ONLY DEPS core buffer coro time async-io)
vtr_test(NAME usb_test SOURCES tests/usb_test.cpp tests/recovery_test.cpp
  tests/usb_hub_watch_test.cpp DEPS usb executor pools simulation)
vtr_test(NAME usb_hid_test SOURCES tests/hid_test.cpp DEPS usb executor pools simulation)
vtr_test(NAME usb_mass_storage_test SOURCES tests/usb_mass_storage_test.cpp DEPS usb executor simulation)
vtr_fuzz(NAME usb_descriptor_fuzz SOURCES fuzz/descriptor_fuzz.cpp DEPS usb
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME usb_mass_storage_fuzz SOURCES fuzz/mass_storage_fuzz.cpp DEPS usb executor simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/mass_storage_corpus)
vtr_benchmark(NAME usb_bench SOURCES benchmarks/usb_bench.cpp DEPS usb)
vtr_example(NAME usb_first SOURCES examples/usb_first.cpp examples/usb_meet.hpp
  DEPS usb executor simulation OUTPUT examples/usb_first.out FOOTPRINT usb)
vtr_example(NAME usb_typing SOURCES examples/usb_typing.cpp examples/usb_typing.hpp
  DEPS usb executor simulation OUTPUT examples/usb_typing.out)
vtr_example(NAME usb_stick SOURCES examples/usb_stick.cpp DEPS usb executor simulation
  OUTPUT examples/usb_stick.out)
# Booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME usb_pi SOURCES examples/usb_pi.cpp
  DEPS usb executor dwc2 bcm2835 aarch64 BOARD aarch64)
