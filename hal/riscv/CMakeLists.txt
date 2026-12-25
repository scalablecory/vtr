cmake_minimum_required(VERSION 3.28)
project(vtr-riscv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

set(riscv_deps core time executor async-io machine regs)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
  vtr_library(NAME riscv KIND machine DEPS ${riscv_deps}
    SOURCES src/machine.cpp src/plic.cpp src/unwind_registers.cpp src/interrupted_frames.cpp)
  # Booted tests need a composition root: platforms/riscv32-virt has them.
elseif(NOT VTR_FREESTANDING)
  # On any host: the NS16550 and machine timer drivers over simulated registers. Nothing
  # here executes a RISC-V instruction.
  vtr_library(NAME riscv KIND machine HEADER_ONLY DEPS ${riscv_deps})
  vtr_test(NAME riscv_drivers_test SOURCES tests/drivers_test.cpp DEPS riscv regs)
  vtr_benchmark(NAME riscv_bench SOURCES benchmarks/mtimer_bench.cpp DEPS riscv regs)
endif()
if(NOT VTR_FREESTANDING OR CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
  # The guide's program; platforms/riscv32-virt boots it (rv_guides_qemu).
  vtr_example(NAME riscv_paint SOURCES examples/riscv_paint.cpp DEPS riscv BOARD riscv32)
endif()
