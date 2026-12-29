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
vtr_test(NAME pico2_wires_test SOURCES tests/pico2_wires_test.cpp DEPS pico2 charconv gpio i2c ti)
if(VTR_COMPILE_TESTS)
  # A program that is wrong in one thing must not compile, with words that say what is wrong
  # (case 0, one that is right, must compile). The include directories are the library's.
  set(refused_1 "SCK is on GPIO 2, 6")
  set(refused_2 "MOSI is on GPIO 3, 7")
  set(refused_3 "belong to the chip's two SPI blocks")
  set(refused_4 "a chip select for each chip")
  set(refused_5 "a pin is twice in one SPI bus")
  set(refused_6 "this_pin_is_no_chip_select_of_the_list")
  set(refused_7 "this_pin_is_no_chip_select_of_the_list")
  set(refused_8 "this_pin_is_no_chip_select_of_the_list")
  set(refused_9 "no matching function|too few arguments")
  set(refused_10 "ignoring return value")
  set(refused_11 "not a constant expression")
  set(refused_12 "say takes texts")
  set(refused_flags ${CMAKE_CURRENT_BINARY_DIR}/refused_flags.rsp)
  set(refused_includes "$<TARGET_PROPERTY:vtr_pico2,INTERFACE_INCLUDE_DIRECTORIES>")
  file(GENERATE OUTPUT ${refused_flags} CONTENT "-I$<JOIN:${refused_includes},\n-I>\n")
  foreach(n RANGE 12)
    add_test(NAME pico2_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} @${refused_flags} ${CMAKE_CURRENT_SOURCE_DIR}/tests/pico2_refused.cpp)
    set_tests_properties(pico2_refused_${n} PROPERTIES TIMEOUT 60 LABELS
      "build-nothing;compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/pico2_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(pico2_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${refused_${n}}")
    endif()
  endforeach()
endif()
vtr_test(NAME pico2_pwm_test SOURCES tests/pico2_pwm_test.cpp DEPS pico2 pwm)
vtr_test(NAME pico2_ends_test SOURCES tests/pico2_ends_test.cpp DEPS pico2 pwm i2c ti)
vtr_benchmark(NAME pico2_bench SOURCES benchmarks/pico2_bench.cpp DEPS pico2)
vtr_example(NAME pico2_hello SOURCES examples/pico2_hello.cpp examples/pico2_hello.hpp
  DEPS pico2 OUTPUT examples/pico2_hello.out)
vtr_example(NAME pico2_hello_board SOURCES examples/pico2_hello_board.cpp examples/pico2_hello.hpp
  DEPS pico2 BOARD arm)
vtr_example(NAME pico2_answers SOURCES examples/pico2_answers.cpp examples/pico2_answers.hpp
  DEPS pico2 charconv OUTPUT examples/pico2_answers.out)
vtr_example(NAME pico2_answers_board SOURCES examples/pico2_answers_board.cpp
  examples/pico2_answers.hpp DEPS pico2 charconv BOARD arm)
vtr_example(NAME pico2_dimmer SOURCES examples/pico2_dimmer.cpp DEPS pico2 adc pwm
  OUTPUT examples/pico2_dimmer.out)
vtr_example(NAME pico2_warmth SOURCES examples/pico2_warmth.cpp DEPS pico2 charconv
  OUTPUT examples/pico2_warmth.out)
vtr_example(NAME pico2_named SOURCES examples/pico2_named.cpp DEPS pico2 usb
  OUTPUT examples/pico2_named.out)
vtr_example(NAME pico2_crossing SOURCES examples/pico2_crossing.cpp examples/pico2_crossing.hpp
  DEPS pico2 OUTPUT examples/pico2_crossing.out)
vtr_example(NAME pico2_crossing_board SOURCES examples/pico2_crossing_board.cpp
  examples/pico2_crossing.hpp DEPS pico2 BOARD arm)
