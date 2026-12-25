cmake_minimum_required(VERSION 3.28)
project(vtr-machine VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME machine KIND portable HEADER_ONLY DEPS core buffer)
vtr_test(NAME machine_test SOURCES tests/machine_test.cpp DEPS machine)
vtr_test(NAME machine_serial_line_test SOURCES tests/machine_serial_line_test.cpp DEPS machine)
vtr_test(NAME machine_host_dma_test SOURCES tests/machine_host_dma_test.cpp DEPS machine)
vtr_test(NAME machine_console_on_test SOURCES tests/machine_console_on_test.cpp DEPS machine)
vtr_test(NAME machine_transfers_test SOURCES tests/machine_transfers_test.cpp DEPS machine)
vtr_benchmark(NAME machine_bench SOURCES benchmarks/machine_bench.cpp DEPS machine)
vtr_example(NAME machine_console SOURCES examples/machine_console.cpp DEPS machine
  OUTPUT examples/machine_console.out FOOTPRINT machine)
vtr_example(NAME machine_dma SOURCES examples/machine_dma.cpp DEPS machine pools
  OUTPUT examples/machine_dma.out)
vtr_example(NAME machine_board SOURCES examples/machine_board.cpp DEPS machine
  OUTPUT examples/machine_board.out)
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  # A board that lacks a part, or has it in another form, must not compile, and the compiler
  # must say which (case 0, a whole board, must compile). The rest of a sentence may be on
  # another line of the message.
  set(refused_1 "the board has no type `dma_memory`")
  set(refused_2 "the board's `dma_memory` lacks")
  set(refused_3 "the board has no type `console`")
  set(refused_4 "the board's `console` has no")
  set(refused_5 "the board has no type `mmio_mapper`")
  set(refused_6 "the board's `mmio_mapper` cannot")
  foreach(n RANGE 6)
    add_test(NAME machine_board_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../../core/buffer/include
      -I${CMAKE_CURRENT_SOURCE_DIR}/../../core/core/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/machine_board_refused.cpp)
    set_property(TEST machine_board_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/machine_board_refused.cpp")
    set_property(TEST machine_board_refused_${n} APPEND PROPERTY LABELS build-nothing)
    if(NOT n EQUAL 0)
      set_tests_properties(machine_board_refused_${n} PROPERTIES
        PASS_REGULAR_EXPRESSION "${refused_${n}}")
    endif()
  endforeach()
endif()
