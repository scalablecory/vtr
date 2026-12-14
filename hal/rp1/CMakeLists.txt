cmake_minimum_required(VERSION 3.28)
project(vtr-rp1 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Raspberry Pi RP1's PCIe endpoint layer (decision 0097): its BARs, the
# blocks handed out once, MSI-X routing with IACK, whole-chip reset recovery, the PLLs and
# clock generators; and the simulated RP1 on pci::testing::sim_config
# (include/vtr/rp1/testing/), which the RP1 block drivers' tests build on. Header-only.
vtr_library(NAME rp1 KIND driver HEADER_ONLY DEPS core machine pci regs gpio async-io)
vtr_test(NAME rp1_test SOURCES tests/rp1_test.cpp tests/rp1_clocks_test.cpp DEPS rp1)
vtr_test(NAME rp1_gpio_test SOURCES tests/rp1_gpio_test.cpp tests/rp1_gpio_irq_test.cpp
         DEPS rp1 gpio coro)
vtr_fuzz(NAME rp1_fuzz SOURCES fuzz/rp1_fuzz.cpp DEPS rp1
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME rp1_bench SOURCES benchmarks/rp1_bench.cpp DEPS rp1)
vtr_example(NAME rp1_example SOURCES examples/rp1_example.cpp DEPS rp1 RUN FOOTPRINT rp1)
