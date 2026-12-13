cmake_minimum_required(VERSION 3.28)
project(vtr-devicetree VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME devicetree KIND portable HEADER_ONLY)
vtr_test(NAME devicetree_test SOURCES tests/devicetree_test.cpp DEPS devicetree)
# The seed trees, by absolute path: __FILE__ is relative under ccache's base_dir.
if(TARGET devicetree_test)
  target_compile_definitions(devicetree_test PRIVATE
    VTR_DEVICETREE_CORPUS="${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus")
endif()
vtr_example(NAME devicetree_example SOURCES examples/devicetree_example.cpp DEPS devicetree RUN
  FOOTPRINT devicetree)
vtr_benchmark(NAME devicetree_bench SOURCES benchmarks/devicetree_bench.cpp DEPS devicetree)
vtr_fuzz(NAME devicetree_fuzz SOURCES fuzz/devicetree_fuzz.cpp DEPS devicetree
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
