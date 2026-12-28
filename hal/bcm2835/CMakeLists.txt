cmake_minimum_required(VERSION 3.28)
project(vtr-bcm2835 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# BCM2835-family peripheral drivers over regs buses (phase 13b): portable register logic,
# tested on any host against register models and booted on QEMU raspi3b by
# platforms/aarch64-kernel.
vtr_library(NAME bcm2835 KIND driver HEADER_ONLY DEPS core regs random time gpio async-io machine i2c i2s spi pwm barrier
  arm buffer sd serial-port)
vtr_test(NAME bcm2835_uart_receiver_test SOURCES tests/bcm2835_uart_receiver_test.cpp
  DEPS bcm2835 regs serial-port)
vtr_test(NAME bcm2835_test SOURCES tests/bcm2835_test.cpp DEPS bcm2835 regs)
# Phase 13f: GPIO (decision 0088's contract over the register model), clocks, thermal,
# board detection and the framebuffer.
vtr_test(NAME bcm2835_gpio_test SOURCES tests/gpio_test.cpp DEPS bcm2835 regs gpio coro)
vtr_test(NAME bcm2835_soc_test SOURCES tests/soc_test.cpp DEPS bcm2835 regs)
vtr_test(NAME bcm2835_gpclk_test SOURCES tests/bcm2835_gpclk_test.cpp DEPS bcm2835 regs gpio core)
vtr_test(NAME bcm2835_pwm_test SOURCES tests/bcm2835_pwm_test.cpp DEPS bcm2835 regs pwm coro)
vtr_test(NAME bcm2835_pcm_test SOURCES tests/bcm2835_pcm_test.cpp
  DEPS bcm2835 regs i2s coro pools)
vtr_test(NAME bcm2835_firmware_test SOURCES tests/firmware_test.cpp DEPS bcm2835 regs)
vtr_test(NAME bcm2835_question_test SOURCES tests/bcm2835_question_test.cpp DEPS bcm2835 regs)
# Phase 13f: the buses (decision 0088's contracts over register models) and DMA.
vtr_test(NAME bcm2835_bsc_test SOURCES tests/bsc_test.cpp DEPS bcm2835 regs i2c coro pools)
vtr_test(NAME bcm2835_bsc_lines_test SOURCES tests/bcm2835_bsc_lines_test.cpp
  DEPS bcm2835 regs i2c coro pools)
vtr_test(NAME bcm2835_spi_test SOURCES tests/spi0_test.cpp DEPS bcm2835 regs spi coro pools)
vtr_test(NAME bcm2835_aux_spi_test SOURCES tests/aux_spi_test.cpp DEPS bcm2835 regs spi coro pools)
vtr_test(NAME bcm2835_dma_test SOURCES tests/dma_test.cpp DEPS bcm2835 regs machine coro pools)
vtr_test(NAME bcm2835_pl011_dma_test SOURCES tests/bcm2835_pl011_dma_test.cpp
  DEPS bcm2835 arm regs machine coro pools)
# SDHOST (decision 0080's host controller) over its register model and the card model.
vtr_test(NAME bcm2835_sdhost_test SOURCES tests/bcm2835_sdhost_test.cpp
  DEPS bcm2835 regs sd executor pools simulation)
vtr_fuzz(NAME sdhost_status_fuzz SOURCES fuzz/sdhost_status_fuzz.cpp DEPS bcm2835 regs sd
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/sdhost_status_corpus)
if(TARGET bcm2835_dma_test) # the model checks a store barrier before each start (0095)
  target_compile_definitions(bcm2835_dma_test PRIVATE VTR_BARRIER_TRACE)
  target_compile_definitions(bcm2835_pl011_dma_test PRIVATE VTR_BARRIER_TRACE)
endif()
# The tests compare `r.error()` with the refusal they expect: libstdc++'s assertions make
# that abort when `r` holds a value, instead of reading the value's bytes as an error.
if(TARGET bcm2835_firmware_test)
  target_compile_definitions(bcm2835_gpio_test PRIVATE _GLIBCXX_ASSERTIONS)
  target_compile_definitions(bcm2835_soc_test PRIVATE _GLIBCXX_ASSERTIONS)
  target_compile_definitions(bcm2835_firmware_test PRIVATE _GLIBCXX_ASSERTIONS)
  foreach(t IN ITEMS bcm2835_bsc_test bcm2835_spi_test bcm2835_aux_spi_test bcm2835_dma_test)
    target_compile_definitions(${t} PRIVATE _GLIBCXX_ASSERTIONS)
  endforeach()
endif()
vtr_fuzz(NAME bcm2835_firmware_fuzz SOURCES fuzz/firmware_fuzz.cpp DEPS bcm2835
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/firmware_corpus)
# take_gpio<17>() over the board's mmio_bus: a write is one store of a constant at a
# constant offset from the bank's base, in AArch64 code (clang-20, -O2).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND EXISTS /usr/bin/clang++-20)
  add_test(NAME bcm2835_gpio_asm_check COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gpio_asm_check.py /usr/bin/clang++-20 ${VTR_ROOT}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/gpio_asm_probe.cpp)
  set_property(TEST bcm2835_gpio_asm_check APPEND PROPERTY LABELS
    "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/gpio_asm_probe.cpp")
  set_property(TEST bcm2835_gpio_asm_check APPEND PROPERTY LABELS "build-target:bcm2835_gpio_test")
endif()
vtr_fuzz(NAME bcm2835_property_fuzz SOURCES fuzz/property_fuzz.cpp DEPS bcm2835
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME bcm2835_bench SOURCES benchmarks/bcm2835_bench.cpp DEPS bcm2835)
vtr_example(NAME bcm2835_mast SOURCES examples/bcm2835_mast.cpp examples/bcm2835_mast.hpp
  DEPS bcm2835 regs OUTPUT examples/bcm2835_mast.out FOOTPRINT bcm2835)
# Its health_of_pi is booted by kernel_guides_raspi3b_qemu (platforms/aarch64-kernel).
vtr_example(NAME bcm2835_mast_pi SOURCES examples/bcm2835_mast_pi.cpp
  DEPS bcm2835 aarch64 regs BOARD aarch64)
