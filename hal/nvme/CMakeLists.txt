cmake_minimum_required(VERSION 3.28)
project(vtr-nvme VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

vtr_library(NAME nvme KIND driver HEADER_ONLY DEPS core buffer async-io pci machine barrier
  allocators coro time)
# The simulated controller (include/vtr/nvme/testing/sim_controller.hpp) serves the tests,
# the fuzz target, the benchmark and the examples.
vtr_test(NAME nvme_test SOURCES tests/nvme_test.cpp DEPS nvme pools coro)
if(TARGET nvme_test) # the model checks a dma_wmb before each submission doorbell (0095)
  target_compile_definitions(nvme_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_test(NAME nvme_drive_test SOURCES tests/nvme_drive_test.cpp DEPS nvme executor simulation)
if(TARGET nvme_drive_test)
  target_compile_definitions(nvme_drive_test PRIVATE VTR_BARRIER_TRACE)
endif()
vtr_fuzz(NAME nvme_fuzz SOURCES fuzz/nvme_fuzz.cpp DEPS nvme pools coro
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME nvme_bench SOURCES benchmarks/nvme_bench.cpp DEPS nvme pools coro)
vtr_example(NAME nvme_first SOURCES examples/nvme_first.cpp examples/disk_report.hpp
  examples/nvme_bench.hpp DEPS nvme executor partition OUTPUT examples/nvme_first.out
  FOOTPRINT nvme)
vtr_example(NAME nvme_file SOURCES examples/nvme_file.cpp examples/nvme_bench.hpp
  DEPS nvme executor block fat partition OUTPUT examples/nvme_file.out)
vtr_example(NAME nvme_load SOURCES examples/nvme_load.cpp examples/nvme_bench.hpp
  DEPS nvme executor coro OUTPUT examples/nvme_load.out)
vtr_example(NAME nvme_keep SOURCES examples/nvme_keep.cpp examples/nvme_bench.hpp
  examples/save_block.hpp DEPS nvme executor OUTPUT examples/nvme_keep.out)
vtr_example(NAME nvme_faults SOURCES examples/nvme_faults.cpp examples/save_block.hpp
  DEPS nvme executor simulation OUTPUT examples/nvme_faults.out)
vtr_example(NAME nvme_drives SOURCES examples/nvme_drives.cpp examples/look_at_drives.hpp
  examples/disk_report.hpp DEPS nvme executor partition simulation
  OUTPUT examples/nvme_drives.out)
# Booted by guides_nvme_qemu (platforms/x86_64-uefi).
vtr_example(NAME nvme_pc SOURCES examples/nvme_pc.cpp examples/look_at_drives.hpp
  examples/disk_report.hpp DEPS nvme executor partition pci x86_64 BOARD x86_64)
