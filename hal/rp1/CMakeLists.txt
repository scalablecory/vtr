cmake_minimum_required(VERSION 3.28)
project(vtr-rp1 VERSION 0.5.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Raspberry Pi RP1's PCIe endpoint layer (decision 0097): its BARs, the
# blocks handed out once, MSI-X routing with IACK, whole-chip reset recovery, the PLLs and
# clock generators; GPIO bank 0 (decision 0088's concepts); the I2C and SPI blocks on
# designware's controllers (decision 0098), and the I²S blocks on its DW_apb_i2s controller;
# the DMA block on its DW_axi_dmac over RP1's SRAM;
# the PWM blocks, clock outputs and the ADC (decision 0099); and the simulated RP1 on
# pci::testing::sim_config (include/vtr/rp1/testing/), which the RP1 block drivers' tests
# build on. Header-only.
vtr_library(NAME rp1 KIND driver HEADER_ONLY DEPS core machine pci regs gpio async-io
            designware i2c spi i2s pwm adc buffer time)
vtr_test(NAME rp1_test SOURCES tests/rp1_test.cpp tests/rp1_clocks_test.cpp
         tests/rp1_gpclk_test.cpp DEPS rp1)
vtr_test(NAME rp1_gpio_test SOURCES tests/rp1_gpio_test.cpp tests/rp1_gpio_irq_test.cpp
         DEPS rp1 gpio coro)
vtr_test(NAME rp1_i2c_test SOURCES tests/rp1_i2c_test.cpp DEPS rp1 coro pools)
vtr_test(NAME rp1_spi_test SOURCES tests/rp1_spi_test.cpp DEPS rp1 coro pools)
vtr_test(NAME rp1_dma_test SOURCES tests/rp1_dma_test.cpp DEPS rp1 coro)
if(TARGET rp1_dma_test)
  target_compile_definitions(rp1_dma_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME rp1_i2s_test SOURCES tests/rp1_i2s_test.cpp DEPS rp1 coro pools)
vtr_test(NAME rp1_pwm_test SOURCES tests/rp1_pwm_test.cpp DEPS rp1 coro)
vtr_test(NAME rp1_adc_test SOURCES tests/rp1_adc_test.cpp DEPS rp1 coro pools)
vtr_fuzz(NAME rp1_fuzz SOURCES fuzz/rp1_fuzz.cpp DEPS rp1
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_fuzz(NAME rp1_gpio_fuzz SOURCES fuzz/rp1_gpio_fuzz.cpp DEPS rp1
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/rp1_gpio_corpus)
vtr_fuzz(NAME rp1_adc_fuzz SOURCES fuzz/rp1_adc_fuzz.cpp DEPS rp1 coro
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/rp1_adc_corpus)
vtr_benchmark(NAME rp1_bench SOURCES benchmarks/rp1_bench.cpp DEPS rp1 gpio coro)
vtr_example(NAME rp1_quiz SOURCES examples/rp1_quiz.cpp examples/rp1_quiz.hpp
  DEPS rp1 gpio pci coro OUTPUT examples/rp1_quiz.out FOOTPRINT rp1)
vtr_example(NAME rp1_quiz_pi5 SOURCES examples/rp1_quiz_pi5.cpp DEPS rp1 gpio pci coro
  BOARD aarch64)
vtr_example(NAME rp1_lost SOURCES examples/rp1_lost.cpp DEPS rp1 gpio pci coro
  OUTPUT examples/rp1_lost.out)
# A static pin's write, clear and toggle over map_bars' mmio_window: one store of a constant
# at a constant offset from SYS_RIO0's base, in AArch64 code (clang-20, -O2).
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING AND EXISTS /usr/bin/clang++-20)
  add_test(NAME rp1_gpio_asm_check COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/rp1_gpio_asm_check.py /usr/bin/clang++-20 ${VTR_ROOT}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/rp1_gpio_asm_probe.cpp)
  set_property(TEST rp1_gpio_asm_check APPEND PROPERTY LABELS
    "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/rp1_gpio_asm_probe.cpp")
  set_property(TEST rp1_gpio_asm_check APPEND PROPERTY LABELS "build-target:rp1_gpio_test")
endif()
