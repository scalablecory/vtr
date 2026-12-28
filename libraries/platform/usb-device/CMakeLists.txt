cmake_minimum_required(VERSION 3.28)
project(vtr-usb-device VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# The device's end of a USB cable (decision 0280): chapter 9 over any controller, text as a serial
# port, and for tests a cable, a plain controller and a host that is moved by hand.
vtr_library(NAME usb-device KIND portable HEADER_ONLY DEPS core coro time usb async-io)
vtr_test(NAME usb_device_wire_test SOURCES tests/usb_device_wire_test.cpp DEPS usb-device)
vtr_test(NAME usb_device_test SOURCES tests/usb_device_test.cpp DEPS usb-device)
vtr_test(NAME usb_device_serial_test SOURCES tests/usb_device_serial_test.cpp DEPS usb-device)
vtr_test(NAME usb_device_typing_test SOURCES tests/usb_device_typing_test.cpp
  DEPS usb-device async-io)
vtr_test(NAME usb_device_typing_states_test SOURCES tests/usb_device_typing_states_test.cpp
  DEPS usb-device async-io)
vtr_test(NAME usb_device_typing_uses_test SOURCES tests/usb_device_typing_uses_test.cpp
  DEPS usb-device async-io)
vtr_test(NAME usb_device_typing_random_test SOURCES tests/usb_device_typing_random_test.cpp
  DEPS usb-device async-io)
vtr_test(NAME usb_device_fuzz_check_test SOURCES tests/usb_device_fuzz_check_test.cpp
  DEPS usb-device)
vtr_fuzz(NAME usb_device_fuzz SOURCES fuzz/usb_device_fuzz.cpp DEPS usb-device
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_test(NAME usb_device_typing_fuzz_check_test
  SOURCES tests/usb_device_typing_fuzz_check_test.cpp DEPS usb-device async-io)
vtr_fuzz(NAME usb_device_typing_fuzz SOURCES fuzz/usb_device_typing_fuzz.cpp
  DEPS usb-device async-io CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/typing_corpus)
vtr_benchmark(NAME usb_device_bench SOURCES benchmarks/usb_device_bench.cpp DEPS usb-device)
vtr_example(NAME usb_device_first SOURCES examples/usb_device_first.cpp DEPS usb-device
  OUTPUT examples/usb_device_first.out FOOTPRINT usb-device)
vtr_example(NAME usb_device_judge SOURCES examples/usb_device_judge.cpp DEPS usb-device
  OUTPUT examples/usb_device_judge.out)
