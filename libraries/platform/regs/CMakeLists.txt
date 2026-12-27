cmake_minimum_required(VERSION 3.28)
project(vtr-regs VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../../cmake/vtr.cmake)

vtr_library(NAME regs KIND portable HEADER_ONLY DEPS core)
vtr_test(NAME regs_test SOURCES tests/regs_test.cpp DEPS regs)
vtr_test(NAME regs_values_test SOURCES tests/regs_values_test.cpp DEPS regs)
vtr_benchmark(NAME regs_bench SOURCES benchmarks/regs_bench.cpp DEPS regs)
vtr_example(NAME regs_hello SOURCES examples/regs_hello.cpp DEPS regs
  OUTPUT examples/regs_hello.out FOOTPRINT regs)
vtr_example(NAME regs_control SOURCES examples/regs_control.cpp DEPS regs
  OUTPUT examples/regs_control.out)
vtr_example(NAME regs_board SOURCES examples/regs_board.cpp DEPS regs BOARD arm)
vtr_example(NAME regs_model SOURCES examples/regs_model.cpp DEPS regs
  OUTPUT examples/regs_model.out)
if(VTR_COMPILE_TESTS)
  # An operation a register's access does not allow must not compile (case 0, every
  # allowed operation, must). The diagnostic is the compiler's: a missing overload.
  foreach(n RANGE 16)
    add_test(NAME regs_refused_${n} COMMAND ${CMAKE_CXX_COMPILER} -std=c++23
      -fsyntax-only -DVTR_CASE=${n} -I${CMAKE_CURRENT_SOURCE_DIR}/include
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/regs_refused.cpp)
    set_property(TEST regs_refused_${n} APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/regs_refused.cpp")
    if(NOT n EQUAL 0)
      set_tests_properties(regs_refused_${n} PROPERTIES WILL_FAIL TRUE)
    endif()
    set_property(TEST regs_refused_${n} APPEND PROPERTY LABELS build-nothing)
  endforeach()
endif()
if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
  # A statically selected write is the volatile store and nothing else (x86-64 code).
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    add_test(NAME regs_asm_check COMMAND ${Python3_EXECUTABLE}
      ${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_check.py ${CMAKE_CXX_COMPILER}
      ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_probe.cpp)
    set_property(TEST regs_asm_check APPEND PROPERTY LABELS
      "compiler-contract:${CMAKE_CURRENT_SOURCE_DIR}/tests/asm_probe.cpp")
    set_property(TEST regs_asm_check APPEND PROPERTY LABELS build-nothing)
  endif()
endif()
