cmake_minimum_required(VERSION 3.28)
project(vtr-spi-nor VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# Serial NOR flash over any spi::device, as a flash::device (decision 0218): the SFDP reader
# and the commands with no I/O, the driver, and a model of the part. Header-only.
vtr_library(NAME spi-nor KIND portable HEADER_ONLY
  DEPS core buffer coro time async-io executor sync random spi flash)
vtr_test(NAME spi_nor_sfdp_test SOURCES tests/spi_nor_sfdp_test.cpp DEPS spi-nor)
vtr_test(NAME spi_nor_test SOURCES tests/spi_nor_test.cpp DEPS spi-nor pools simulation)
vtr_test(NAME spi_nor_open_test SOURCES tests/spi_nor_open_test.cpp DEPS spi-nor pools simulation)
vtr_test(NAME spi_nor_reopen_test SOURCES tests/spi_nor_reopen_test.cpp
  DEPS spi-nor pools simulation)
vtr_fuzz(NAME sfdp_fuzz SOURCES fuzz/sfdp_fuzz.cpp DEPS spi-nor
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME spi_nor_first SOURCES examples/spi_nor_first.cpp examples/bench.hpp
  examples/chip_facts.hpp DEPS spi-nor pools simulation OUTPUT examples/spi_nor_first.out
  FOOTPRINT spi-nor)
vtr_example(NAME spi_nor_update SOURCES examples/spi_nor_update.cpp examples/bench.hpp
  DEPS spi-nor pools simulation OUTPUT examples/spi_nor_update.out)
vtr_example(NAME spi_nor_pi SOURCES examples/spi_nor_pi.cpp examples/chip_facts.hpp
  DEPS spi-nor pools bcm2835 BOARD aarch64)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(spi_nor_cost_output "")
if(CMAKE_CXX_FLAGS OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # other frames: a sanitizer's, or another target's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(spi_nor_cost_output OUTPUT examples/spi_nor_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(spi_nor_cost_output OUTPUT examples/spi_nor_cost.clang.out)
endif()
vtr_example(NAME spi_nor_cost SOURCES examples/spi_nor_cost.cpp examples/bench.hpp
  DEPS spi-nor pools simulation ${spi_nor_cost_output})
vtr_benchmark(NAME spi_nor_bench SOURCES benchmarks/spi_nor_bench.cpp
  DEPS spi-nor pools simulation)
