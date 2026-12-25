cmake_minimum_required(VERSION 3.28)
project(vtr-sdhci VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# An SD Host Controller (SDHCI) as an sd::host_controller (phase 13b, decision 0080): the
# BCM283x's Arasan "EMMC" block, QEMU's raspi3b and sdhci-pci. Programmed I/O or ADMA2,
# 32-bit accesses only. Header-only.
vtr_library(NAME sdhci KIND driver HEADER_ONLY DEPS core buffer time async-io regs sd machine
  barrier)
vtr_test(NAME sdhci_test SOURCES tests/sdhci_test.cpp DEPS sdhci executor pools simulation)
vtr_test(NAME sdhci_adma2_test SOURCES tests/sdhci_adma2_test.cpp DEPS sdhci sdio executor pools
  simulation)
if(TARGET sdhci_adma2_test) # the model checks a dma_wmb before each command that starts DMA
  target_compile_definitions(sdhci_adma2_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME sdhci_sdio_test SOURCES tests/sdhci_sdio_test.cpp DEPS sdhci sdio executor
  simulation)
vtr_fuzz(NAME sdhci_status_fuzz SOURCES fuzz/status_fuzz.cpp DEPS sdhci sdio executor pools
  simulation CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME sdhci_bench SOURCES benchmarks/sdhci_bench.cpp DEPS sdhci executor pools
  simulation)
vtr_example(NAME sdhci_first SOURCES examples/sdhci_first.cpp examples/card_report.hpp
  examples/slot_bench.hpp DEPS sdhci sd executor OUTPUT examples/sdhci_first.out
  FOOTPRINT sdhci)
vtr_example(NAME sdhci_blocks SOURCES examples/sdhci_blocks.cpp examples/slot_bench.hpp
  DEPS sdhci sd executor OUTPUT examples/sdhci_blocks.out)
vtr_example(NAME sdhci_log SOURCES examples/sdhci_log.cpp examples/slot_bench.hpp
  DEPS sdhci sd executor block fat partition OUTPUT examples/sdhci_log.out)
vtr_example(NAME sdhci_faults SOURCES examples/sdhci_faults.cpp examples/slot_bench.hpp
  DEPS sdhci sd executor OUTPUT examples/sdhci_faults.out)
# Booted by kernel_guides_sd_qemu (platforms/aarch64-kernel).
vtr_example(NAME sdhci_pi SOURCES examples/sdhci_pi.cpp examples/card_report.hpp
  DEPS sdhci sd executor bcm2835 aarch64 regs BOARD aarch64)
foreach(t sdhci_status_fuzz sdhci_bench)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
