cmake_minimum_required(VERSION 3.28)
project(vtr-lan95xx VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The SMSC/Microchip LAN95xx USB Ethernet controllers (the Pi 3B's LAN9514) as an
# io::packet_device over any usb::host_controller (phase 13b, decision 0081). Header-only.
vtr_library(NAME lan95xx KIND driver HEADER_ONLY DEPS core buffer coro time async-io usb)
vtr_test(NAME lan95xx_test SOURCES tests/lan95xx_test.cpp DEPS lan95xx executor pools simulation)
vtr_fuzz(NAME lan95xx_rx_fuzz SOURCES fuzz/rx_fuzz.cpp DEPS lan95xx executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME lan95xx_bench SOURCES benchmarks/lan95xx_bench.cpp DEPS lan95xx executor pools
  simulation)
vtr_example(NAME lan95xx_example SOURCES examples/lan95xx_example.cpp DEPS lan95xx executor pools
  simulation RUN FOOTPRINT lan95xx)
foreach(t lan95xx_rx_fuzz lan95xx_bench lan95xx_example)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
