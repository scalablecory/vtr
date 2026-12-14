cmake_minimum_required(VERSION 3.28)
project(vtr-aarch64 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

set(aarch64_deps core random time executor async-io buffer pci machine regs crypto arm)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  vtr_library(NAME aarch64 KIND machine DEPS ${aarch64_deps}
    SOURCES src/machine.cpp src/vectors.cpp src/console.cpp src/smp.cpp src/cache.cpp
            src/unwind_registers.cpp)
  # Booted tests need a composition root: platforms/aarch64-uefi has them.
elseif(NOT VTR_FREESTANDING)
  # On any host: the page tables. Nothing here executes an AArch64 instruction. (The GIC
  # and PL011 drivers are hal/arm's, tested there.)
  vtr_library(NAME aarch64 KIND machine HEADER_ONLY DEPS ${aarch64_deps})
  vtr_test(NAME aarch64_drivers_test SOURCES tests/drivers_test.cpp DEPS aarch64 regs)
  vtr_test(NAME aarch64_crypto_features_test SOURCES tests/crypto_features_test.cpp
    DEPS aarch64 crypto)
  vtr_benchmark(NAME aarch64_bench SOURCES benchmarks/page_tables_bench.cpp DEPS aarch64)
  vtr_example(NAME aarch64_example SOURCES examples/page_tables_example.cpp DEPS aarch64 RUN)
endif()
