cmake_minimum_required(VERSION 3.28)
project(vtr-arm VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Arm IP blocks shared by Arm boards (decisions 0025, 0036): the GICv2 (GIC-400) and its
# v2m MSI frame, and the PL011 UART with its interrupt-driven port and byte stream.
# Portable register logic over regs buses; the machine code that runs them is
# hal/aarch64's, the boards' platforms/aarch64-*.
vtr_library(NAME arm KIND driver HEADER_ONLY DEPS regs async-io time buffer serial-port)
vtr_test(NAME arm_test SOURCES tests/arm_test.cpp DEPS arm regs pools coro)
# The stream contract runs three times (polled, and by interrupts with level and edge
# receive interrupts), a character a step: minutes on a loaded machine's debug build.
if(TEST arm_test)
  set_tests_properties(arm_test PROPERTIES TIMEOUT 600)
endif()
vtr_test(NAME arm_pl011_receiver_test SOURCES tests/arm_pl011_receiver_test.cpp
  DEPS arm regs coro serial-port)
vtr_test(NAME arm_pl031_test SOURCES tests/arm_pl031_test.cpp DEPS arm regs)
vtr_fuzz(NAME arm_pl011_fuzz SOURCES fuzz/pl011_fuzz.cpp DEPS arm regs pools coro
  CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME arm_bench SOURCES benchmarks/arm_bench.cpp DEPS arm)
vtr_example(NAME arm_scanner SOURCES examples/arm_scanner.cpp examples/arm_scanner.hpp
  DEPS arm regs pools coro async-io OUTPUT examples/arm_scanner.out FOOTPRINT arm)
vtr_example(NAME arm_queue SOURCES examples/arm_queue.cpp examples/arm_scanner.hpp
  DEPS arm regs pools coro async-io OUTPUT examples/arm_queue.out)
vtr_example(NAME arm_silence SOURCES examples/arm_silence.cpp
  DEPS arm regs pools coro executor async-io OUTPUT examples/arm_silence.out)
# Booted by kernel_guides_virt_qemu (platforms/aarch64-kernel).
vtr_example(NAME arm_scanner_virt SOURCES examples/arm_scanner_virt.cpp
  DEPS arm aarch64 executor pools BOARD aarch64)
