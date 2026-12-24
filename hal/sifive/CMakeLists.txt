cmake_minimum_required(VERSION 3.28)
project(vtr-sifive VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# SiFive IP blocks, header-only over any regs::bus: the SPI controller of the FU540-C000
# (QEMU's sifive_u), as decision 0088's spi::controller, and its register model.
vtr_library(NAME sifive KIND driver HEADER_ONLY DEPS core regs time async-io buffer spi)
vtr_test(NAME sifive_spi_test SOURCES tests/sifive_spi_test.cpp DEPS sifive coro pools)
if(TARGET sifive_spi_test) # an error() read from a result that holds a value aborts
  target_compile_definitions(sifive_spi_test PRIVATE _GLIBCXX_ASSERTIONS)
endif()
vtr_benchmark(NAME sifive_bench SOURCES benchmarks/sifive_bench.cpp DEPS sifive coro pools)
vtr_example(NAME sifive_flash SOURCES examples/sifive_flash.cpp DEPS sifive coro pools
  OUTPUT examples/sifive_flash.out FOOTPRINT sifive)
