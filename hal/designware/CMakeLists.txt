cmake_minimum_required(VERSION 3.28)
project(vtr-designware VERSION 0.2.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Synopsys DesignWare APB peripherals any SoC may carry (decision 0098): DW_apb_i2c's register
# map and timing (shared with hal/rp2350's synchronous master) and its decision 0088 I²C
# controller; DW_apb_ssi's SPI controller; DW_apb_i2s's I²S controller; DW_axi_dmac and its lease
# queue. Header-only, over any regs::bus; the register models in include/vtr/designware/testing/
# are what RP1's tests attach.
vtr_library(NAME designware KIND driver HEADER_ONLY
            DEPS core regs i2c spi i2s time async-io buffer machine barrier)
vtr_test(NAME designware_dma_test SOURCES tests/designware_dma_test.cpp DEPS designware coro)
if(TARGET designware_dma_test)
  target_compile_definitions(designware_dma_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME designware_i2c_test SOURCES tests/designware_i2c_test.cpp DEPS designware coro pools)
vtr_test(NAME designware_ssi_test SOURCES tests/designware_ssi_test.cpp DEPS designware coro pools)
vtr_test(NAME designware_ssi_dma_test SOURCES tests/designware_ssi_dma_test.cpp
         DEPS designware coro pools)
if(TARGET designware_ssi_dma_test)
  target_compile_definitions(designware_ssi_dma_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME designware_i2s_test SOURCES tests/designware_i2s_test.cpp DEPS designware coro pools)
vtr_fuzz(NAME designware_fuzz SOURCES fuzz/designware_fuzz.cpp DEPS designware coro pools
         CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_benchmark(NAME designware_bench SOURCES benchmarks/designware_bench.cpp
              DEPS designware coro pools)
vtr_example(NAME designware_example SOURCES examples/designware_example.cpp
            DEPS designware coro pools RUN FOOTPRINT designware)
