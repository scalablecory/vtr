cmake_minimum_required(VERSION 3.28)
project(vtr-pico2 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# A Raspberry Pi Pico 2 as one object that is given the list of what a program uses (decision
# 0276), over the chip's drivers in rp2350. Header-only. platforms/rp2350-pico2 has the
# start-up and makes the images.
vtr_library(NAME pico2 KIND driver HEADER_ONLY
  DEPS core regs time coro executor async-io buffer adc gpio i2c i2s pools pwm serial-bus arm
    rp2350 spi usb-device)
vtr_test(NAME pico2_spi_test SOURCES tests/pico2_spi_test.cpp DEPS pico2 spi serial-bus)
vtr_test(NAME pico2_adc_test SOURCES tests/pico2_adc_test.cpp DEPS pico2 adc)
vtr_test(NAME pico2_usb_text_test SOURCES tests/pico2_usb_text_test.cpp
  DEPS pico2 usb-device i2s)
vtr_test(NAME pico2_typing_test SOURCES tests/pico2_typing_test.cpp DEPS pico2 usb-device)
vtr_test(NAME pico2_sound_test SOURCES tests/pico2_sound_test.cpp DEPS pico2 i2s random)
vtr_test(NAME pico2_computer_test SOURCES tests/pico2_computer_test.cpp DEPS pico2 regs)
vtr_test(NAME pico2_wires_test SOURCES tests/pico2_wires_test.cpp DEPS pico2 gpio i2c ti)
vtr_test(NAME pico2_pwm_test SOURCES tests/pico2_pwm_test.cpp DEPS pico2 pwm)
vtr_test(NAME pico2_ends_test SOURCES tests/pico2_ends_test.cpp DEPS pico2 pwm i2c ti)
vtr_benchmark(NAME pico2_bench SOURCES benchmarks/pico2_bench.cpp DEPS pico2)
vtr_example(NAME pico2_hello SOURCES examples/pico2_hello.cpp examples/pico2_hello.hpp
  DEPS pico2 OUTPUT examples/pico2_hello.out)
vtr_example(NAME pico2_hello_board SOURCES examples/pico2_hello_board.cpp examples/pico2_hello.hpp
  DEPS pico2 BOARD arm)
vtr_example(NAME pico2_named SOURCES examples/pico2_named.cpp DEPS pico2 usb
  OUTPUT examples/pico2_named.out)
vtr_example(NAME pico2_crossing SOURCES examples/pico2_crossing.cpp examples/pico2_crossing.hpp
  DEPS pico2 OUTPUT examples/pico2_crossing.out)
vtr_example(NAME pico2_crossing_board SOURCES examples/pico2_crossing_board.cpp
  examples/pico2_crossing.hpp DEPS pico2 BOARD arm)
