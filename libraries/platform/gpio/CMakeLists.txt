cmake_minimum_required(VERSION 3.28)
project(vtr-gpio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# GPIO concepts (decision 0088): pins with static or run-time indexes, digital input,
# output and toggle, edge interrupts as an awaitable, pin mux and pads, claims, the
# set/clear/level register layout, a push button (decision 0243), a simulated bank and the
# contract suite.
vtr_library(NAME gpio KIND portable HEADER_ONLY DEPS core buffer coro time async-io regs)
vtr_test(NAME gpio_test SOURCES tests/gpio_test.cpp DEPS gpio)
vtr_test(NAME gpio_button_test SOURCES tests/gpio_button_test.cpp
  DEPS gpio executor simulation)
vtr_benchmark(NAME gpio_bench SOURCES benchmarks/gpio_bench.cpp DEPS gpio)
vtr_example(NAME gpio_first SOURCES examples/gpio_first.cpp DEPS gpio
  OUTPUT examples/gpio_first.out FOOTPRINT gpio)
vtr_example(NAME gpio_lamp SOURCES examples/gpio_lamp.cpp examples/gpio_lamp.hpp
  DEPS gpio executor simulation OUTPUT examples/gpio_lamp.out)
vtr_example(NAME gpio_dimmer SOURCES examples/gpio_dimmer.cpp DEPS gpio executor simulation
  OUTPUT examples/gpio_dimmer.out)
vtr_example(NAME gpio_ready SOURCES examples/gpio_ready.cpp DEPS gpio executor simulation
  OUTPUT examples/gpio_ready.out)
# Booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME gpio_pi SOURCES examples/gpio_pi.cpp DEPS gpio executor bcm2835
  BOARD aarch64)
if(VTR_COMPILE_TESTS)
  # Uses the concepts do not allow must not compile (case 0, the allowed ones, must).
  set(gpio_includes -I${CMAKE_CURRENT_SOURCE_DIR}/include
    -I${CMAKE_CURRENT_SOURCE_DIR}/../regs/include)
  foreach(n 0 1 2 3)
    add_test(NAME gpio_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23 -fsyntax-only
      -DVTR_CASE=${n} ${gpio_includes} ${CMAKE_CURRENT_SOURCE_DIR}/tests/gpio_refused.cpp)
    set_property(TEST gpio_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/gpio_refused.cpp")
    # The compiler is all it needs; the label keeps check.py from building the tree.
    set_property(TEST gpio_refused_${n} APPEND PROPERTY LABELS "build-target:gpio_test")
    if(NOT n EQUAL 0)
      set_tests_properties(gpio_refused_${n} PROPERTIES WILL_FAIL TRUE)
    endif()
  endforeach()
endif()
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  # A static pin's write is one store of a constant to a constant address (x86-64 code).
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    add_test(NAME gpio_asm_check COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_check.py ${CMAKE_CXX_COMPILER}
      ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/../regs/include --
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_probe.cpp)
    set_property(TEST gpio_asm_check APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_probe.cpp")
    set_property(TEST gpio_asm_check APPEND PROPERTY LABELS "build-target:gpio_test")
  endif()
endif()
