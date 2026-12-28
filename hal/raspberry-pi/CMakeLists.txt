cmake_minimum_required(VERSION 3.28)
project(vtr-raspberry-pi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# A Raspberry Pi's parts as objects that start with one call (decision 0246): the board with
# its firmware, the card slot over sdhci, the USB port over dwc2, the network socket over
# lan95xx. Header-only.
vtr_library(NAME raspberry-pi KIND driver HEADER_ONLY DEPS core buffer charconv coro async-io
  executor machine regs text-grid time gpio serial-port arm bcm2835 sd sdhci usb dwc2 lan95xx)
vtr_test(NAME raspberry_pi_board_test SOURCES tests/raspberry_pi_board_test.cpp tests/bench.hpp
  DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_computer_test SOURCES tests/raspberry_pi_computer_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor pools simulation)
if(TARGET raspberry_pi_computer_test)
  target_compile_definitions(raspberry_pi_computer_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME raspberry_pi_screen_test SOURCES tests/raspberry_pi_screen_test.cpp tests/bench.hpp
  DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_card_slot_test SOURCES tests/raspberry_pi_card_slot_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_serial_port_test SOURCES tests/raspberry_pi_serial_port_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_watchdog_test SOURCES tests/raspberry_pi_watchdog_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor simulation)
vtr_test(NAME raspberry_pi_usb_port_test SOURCES tests/raspberry_pi_usb_port_test.cpp
  tests/bench.hpp DEPS raspberry-pi executor pools simulation)
if(TARGET raspberry_pi_usb_port_test) # the model checks a store barrier before each transfer
  target_compile_definitions(raspberry_pi_usb_port_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME raspberry_pi_network_socket_test SOURCES tests/raspberry_pi_network_socket_test.cpp
  tests/bench.hpp DEPS raspberry-pi allocators executor pools simulation)
if(TARGET raspberry_pi_network_socket_test) # its pages are its own: refused_frames.hpp
  set_target_properties(raspberry_pi_network_socket_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(raspberry_pi_network_socket_test
    PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0 VTR_BARRIER_TRACE)
endif()
vtr_test(NAME raspberry_pi_parcels_test SOURCES tests/raspberry_pi_parcels_test.cpp
  examples/parcel_bench.hpp examples/parcel_counter.hpp
  DEPS raspberry-pi executor pools simulation)
vtr_test(NAME raspberry_pi_random_scans_test SOURCES tests/raspberry_pi_random_scans_test.cpp
  examples/parcel_bench.hpp
  DEPS raspberry-pi executor pools simulation)
vtr_test(NAME raspberry_pi_scale_test SOURCES tests/raspberry_pi_scale_test.cpp
  examples/parcel_bench.hpp examples/scale_display.hpp
  DEPS raspberry-pi executor pools simulation)
vtr_benchmark(NAME raspberry_pi_bench SOURCES benchmarks/raspberry_pi_bench.cpp
  DEPS raspberry-pi executor simulation)
vtr_example(NAME raspberry_pi_first SOURCES examples/raspberry_pi_first.cpp examples/desk.hpp
  DEPS raspberry-pi executor pools simulation OUTPUT examples/raspberry_pi_first.out
  FOOTPRINT raspberry-pi)
vtr_example(NAME raspberry_pi_library SOURCES examples/raspberry_pi_library.cpp
  examples/library_desk.hpp examples/library_bench.hpp
  DEPS raspberry-pi arena executor http net-config net-config-testing netstack pools simulation
  OUTPUT examples/raspberry_pi_library.out)
# parcel_counter.hpp is booted by kernel_parcel_counter_qemu (platforms/aarch64-kernel).
vtr_example(NAME parcel_counter SOURCES examples/parcel_counter.cpp examples/parcel_counter.hpp
  examples/parcel_bench.hpp
  DEPS raspberry-pi executor pools simulation OUTPUT examples/parcel_counter.out)
# scale_display.hpp is booted by kernel_scale_display_qemu (platforms/aarch64-kernel).
vtr_example(NAME scale_display SOURCES examples/scale_display.cpp examples/scale_display.hpp
  examples/parcel_bench.hpp
  DEPS raspberry-pi executor pools simulation OUTPUT examples/scale_display.out)
vtr_example(NAME parcel_scale SOURCES examples/parcel_scale.cpp examples/parcel_scale.hpp
  examples/parcel_bench.hpp
  DEPS raspberry-pi executor pools simulation OUTPUT examples/parcel_scale.out)
vtr_example(NAME raspberry_pi_guard SOURCES examples/raspberry_pi_guard.cpp
  DEPS raspberry-pi executor simulation OUTPUT examples/raspberry_pi_guard.out)
# Booted by kernel_guides_desk_qemu and kernel_guides_library_qemu (platforms/aarch64-kernel).
vtr_example(NAME raspberry_pi_desk SOURCES examples/raspberry_pi_desk.cpp examples/desk.hpp
  DEPS raspberry-pi executor pools aarch64 BOARD aarch64)
vtr_example(NAME raspberry_pi_library_pi SOURCES examples/raspberry_pi_library_pi.cpp
  examples/library_desk.hpp
  DEPS raspberry-pi arena executor http net-config netstack pools aarch64 BOARD aarch64)
