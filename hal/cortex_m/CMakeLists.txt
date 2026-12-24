cmake_minimum_required(VERSION 3.28)
project(vtr-cortex-m VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

set(cortex_m_deps core time executor async-io machine regs)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  vtr_library(NAME cortex_m KIND machine DEPS ${cortex_m_deps}
    SOURCES src/machine.cpp src/unwind_registers.cpp)
  # Booted tests need a composition root: platforms/mps2-an505 has them.
elseif(NOT VTR_FREESTANDING)
  # On any host: the CMSDK UART and timer drivers over simulated registers, and the time
  # base's wrap arithmetic. Nothing here executes an Arm instruction.
  vtr_library(NAME cortex_m KIND machine HEADER_ONLY DEPS ${cortex_m_deps})
  vtr_test(NAME cortex_m_drivers_test SOURCES tests/drivers_test.cpp DEPS cortex_m regs)
  vtr_benchmark(NAME cortex_m_bench SOURCES benchmarks/time_base_bench.cpp DEPS cortex_m)
endif()
if(NOT VTR_FREESTANDING OR CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  # The guide's programs; platforms/mps2-an505 boots them (cm_guides_qemu).
  vtr_example(NAME cortex_m_door SOURCES examples/cortex_m_door.cpp DEPS cortex_m BOARD arm)
endif()
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  # interrupt_hook.hpp has an Arm instruction in it, which no other compiler takes.
  vtr_example(NAME cortex_m_meter SOURCES examples/cortex_m_meter.cpp DEPS cortex_m BOARD arm)
endif()
