cmake_minimum_required(VERSION 3.28)
project(vtr-raspberry-pi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# A Raspberry Pi's parts as objects that start with one call (decision 0246): the board with
# its firmware, the card slot over sdhci, the USB port over dwc2. Header-only.
vtr_library(NAME raspberry-pi KIND driver HEADER_ONLY DEPS core machine regs time bcm2835 sd sdhci
  usb dwc2)
vtr_test(NAME raspberry_pi_board_test SOURCES tests/raspberry_pi_board_test.cpp tests/bench.hpp
  DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_card_slot_test SOURCES tests/raspberry_pi_card_slot_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_usb_port_test SOURCES tests/raspberry_pi_usb_port_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor pools simulation)
if(TARGET raspberry_pi_usb_port_test) # the model checks a store barrier before each transfer
  target_compile_definitions(raspberry_pi_usb_port_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_benchmark(NAME raspberry_pi_bench SOURCES benchmarks/raspberry_pi_bench.cpp
  DEPS raspberry-pi executor simulation)
vtr_example(NAME raspberry_pi_first SOURCES examples/raspberry_pi_first.cpp examples/desk.hpp
  DEPS raspberry-pi executor pools simulation OUTPUT examples/raspberry_pi_first.out
  FOOTPRINT raspberry-pi)
# Booted by kernel_guides_desk_qemu (platforms/aarch64-kernel).
vtr_example(NAME raspberry_pi_desk SOURCES examples/raspberry_pi_desk.cpp examples/desk.hpp
  DEPS raspberry-pi executor pools aarch64 BOARD aarch64)
