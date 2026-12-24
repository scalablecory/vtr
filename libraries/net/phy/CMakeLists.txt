cmake_minimum_required(VERSION 3.28)
project(vtr-phy VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

# MDIO and generic Ethernet PHYs (phase 13b): IEEE 802.3 clause 22 and 45 register logic over
# any bus with read and write; the MAC drivers in hal/ provide the bus. Header-only.
vtr_library(NAME phy KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME phy_test SOURCES tests/phy_test.cpp DEPS phy)
vtr_fuzz(NAME phy_registers_fuzz SOURCES fuzz/registers_fuzz.cpp DEPS phy
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME phy_bench SOURCES benchmarks/phy_bench.cpp DEPS phy)
# The usage guide's programs (USAGE.md), their output checked.
vtr_example(NAME phy_link SOURCES examples/phy_link.cpp DEPS phy FOOTPRINT phy
  OUTPUT examples/phy_link.out)
foreach(example phy_bus phy_follow phy_ten_gig)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp DEPS phy
    OUTPUT examples/${example}.out)
endforeach()
foreach(t phy_bench phy_link phy_bus phy_follow phy_ten_gig)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
