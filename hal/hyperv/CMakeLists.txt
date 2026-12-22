cmake_minimum_required(VERSION 3.28)
project(vtr-hyperv VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Hyper-V guest (decision 0200): the hypervisor's own interface. x86-64 only.
set(hyperv_deps core time executor async-io x86_64)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  vtr_library(NAME hyperv KIND machine DEPS ${hyperv_deps}
    SOURCES src/synic.cpp src/timer.cpp)
  # Booted tests need a composition root: platforms/x86_64-uefi has them (hyperv_*_qemu).
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  # On an x86-64 host: everything but the idle wait, on a scripted hypervisor
  # (tests/hypervisor_model.hpp).
  vtr_library(NAME hyperv KIND machine DEPS ${hyperv_deps} SOURCES src/synic.cpp)
  vtr_test(NAME hyperv_test SOURCES tests/hyperv_test.cpp DEPS hyperv)
  vtr_test(NAME hyperv_synic_test SOURCES tests/hyperv_synic_test.cpp DEPS hyperv)
  vtr_fuzz(NAME hyperv_host_fuzz SOURCES fuzz/host_fuzz.cpp DEPS hyperv
           CORPUS ${CMAKE_CURRENT_LIST_DIR}/fuzz/corpus)
  vtr_benchmark(NAME hyperv_bench SOURCES benchmarks/hyperv_bench.cpp DEPS hyperv)
  vtr_example(NAME hyperv_example SOURCES examples/hyperv_example.cpp DEPS hyperv RUN
              FOOTPRINT hyperv)
endif()
