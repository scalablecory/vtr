cmake_minimum_required(VERSION 3.28)
project(vtr-sdio VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# SDIO cards over a controller that can take them (decision 0219): the commands, registers
# and the CIS reader without I/O, the bus, and a simulated card. Header-only.
vtr_library(NAME sdio KIND portable HEADER_ONLY
  DEPS core buffer coro time async-io executor sync sd)
vtr_test(NAME sdio_protocol_test SOURCES tests/sdio_protocol_test.cpp DEPS sdio)
vtr_test(NAME sdio_bus_test SOURCES tests/sdio_bus_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_enable_test SOURCES tests/sdio_enable_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_fault_test SOURCES tests/sdio_fault_test.cpp DEPS sdio pools simulation)
vtr_test(NAME sdio_logged_card_test SOURCES tests/sdio_logged_card_test.cpp
  DEPS sdio pools simulation)
vtr_fuzz(NAME sdio_card_fuzz SOURCES fuzz/sdio_card_fuzz.cpp DEPS sdio pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_example(NAME sdio_first SOURCES examples/sdio_first.cpp examples/io_card_facts.hpp
  DEPS sdio simulation OUTPUT examples/sdio_first.out FOOTPRINT sdio)
vtr_example(NAME sdio_frames SOURCES examples/sdio_frames.cpp DEPS sdio simulation
  OUTPUT examples/sdio_frames.out)
vtr_example(NAME sdio_pi SOURCES examples/sdio_pi.cpp examples/io_card_facts.hpp
  DEPS sdio sdhci bcm2835 BOARD aarch64)
# The frames' bytes are the compiler's: the guide shows two builds, and others only build it.
set(sdio_cost_output "")
if(CMAKE_CXX_FLAGS OR CMAKE_CROSSCOMPILING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # other frames: a sanitizer's, or another target's
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(sdio_cost_output OUTPUT examples/sdio_cost.gcc.out)
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(sdio_cost_output OUTPUT examples/sdio_cost.clang.out)
endif()
vtr_example(NAME sdio_cost SOURCES examples/sdio_cost.cpp DEPS sdio simulation
  ${sdio_cost_output})
vtr_benchmark(NAME sdio_bench SOURCES benchmarks/sdio_bench.cpp DEPS sdio pools simulation)
