cmake_minimum_required(VERSION 3.28)
project(vtr-devicetree VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME devicetree KIND portable HEADER_ONLY)
vtr_test(NAME devicetree_test
  SOURCES tests/devicetree_test.cpp tests/devicetree_references_test.cpp
          tests/devicetree_board_test.cpp DEPS devicetree)
# The seed trees, by absolute path: __FILE__ is relative under ccache's base_dir.
if(TARGET devicetree_test)
  target_compile_definitions(devicetree_test PRIVATE
    VTR_DEVICETREE_CORPUS="${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus")
endif()
# The examples read the seed trees that describe whole boards.
set(boards ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
vtr_example(NAME devicetree_board SOURCES examples/devicetree_board.cpp DEPS devicetree core
  OUTPUT examples/devicetree_board.out STATUS 1 FOOTPRINT devicetree # README.md is no tree
  ARGS ${boards}/qemu_raspi4b ${boards}/qemu_zcu102 ${boards}/qemu_virt
       ${CMAKE_CURRENT_LIST_DIR}/README.md)
vtr_example(NAME devicetree_driver SOURCES examples/devicetree_driver.cpp DEPS devicetree core
  OUTPUT examples/devicetree_driver.out
  ARGS ${boards}/qemu_raspi3b ${boards}/qemu_raspi4b ${boards}/qemu_virt ${boards}/qemu_zcu102)
vtr_example(NAME devicetree_damaged SOURCES examples/devicetree_damaged.cpp DEPS devicetree core
  OUTPUT examples/devicetree_damaged.out ARGS ${boards}/qemu_raspi4b)
vtr_example(NAME devicetree_image SOURCES examples/devicetree_image.cpp DEPS devicetree
  BOARD aarch64)
vtr_benchmark(NAME devicetree_bench SOURCES benchmarks/devicetree_bench.cpp DEPS devicetree)
vtr_fuzz(NAME devicetree_fuzz SOURCES fuzz/devicetree_fuzz.cpp DEPS devicetree
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
