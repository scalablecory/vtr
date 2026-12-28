cmake_minimum_required(VERSION 3.28)
project(vtr-dwc2 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The Synopsys DWC2 USB OTG controller as a host in buffer DMA mode (phase 13b, decision
# 0070): the BCM283x's USB, QEMU raspi3b's. A usb::host_controller. Header-only.
vtr_library(NAME dwc2 KIND driver HEADER_ONLY DEPS core buffer async-io machine regs usb barrier)
vtr_test(NAME dwc2_test SOURCES tests/dwc2_test.cpp DEPS dwc2 executor pools simulation)
vtr_test(NAME dwc2_split_test SOURCES tests/dwc2_split_test.cpp DEPS dwc2 executor pools simulation)
vtr_test(NAME dwc2_doubt_test SOURCES tests/dwc2_doubt_test.cpp DEPS dwc2 executor pools simulation)
vtr_test(NAME dwc2_storage_test SOURCES tests/dwc2_storage_test.cpp DEPS dwc2 executor simulation)
vtr_test(NAME dwc2_next_port_test SOURCES tests/dwc2_next_port_test.cpp
  DEPS dwc2 executor pools simulation allocators)
vtr_test(NAME dwc2_root_watch_test SOURCES tests/dwc2_root_watch_test.cpp
  DEPS dwc2 executor pools simulation allocators)
# A shard for each part of the contract: the model steps through each microframe.
vtr_test(NAME dwc2_sockets_test SOURCES tests/dwc2_sockets_test.cpp
  DEPS dwc2 executor pools simulation allocators SHARDS 4)
foreach(t dwc2_test dwc2_split_test dwc2_doubt_test dwc2_storage_test dwc2_next_port_test dwc2_root_watch_test
    dwc2_sockets_test)
  if(TARGET ${t}) # the model checks a dma_wmb before each channel enable (0095)
    target_compile_definitions(${t} PRIVATE VTR_BARRIER_TRACE)
  endif()
endforeach()
foreach(t dwc2_next_port_test dwc2_root_watch_test dwc2_sockets_test)
  if(TARGET ${t}) # a page source of its own (vtr/allocators/testing/refused_frames.hpp)
    set_target_properties(${t} PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
    target_compile_definitions(${t} PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
  endif()
endforeach()
vtr_fuzz(NAME dwc2_channel_fuzz SOURCES fuzz/channel_fuzz.cpp DEPS dwc2 executor pools
  simulation CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME dwc2_bench SOURCES benchmarks/dwc2_bench.cpp DEPS dwc2 executor pools
  simulation)
vtr_example(NAME dwc2_first SOURCES examples/dwc2_first.cpp examples/usb_list.hpp
  examples/pi_bench.hpp DEPS dwc2 executor pools simulation OUTPUT examples/dwc2_first.out
  FOOTPRINT dwc2)
foreach(example dwc2_keys dwc2_faults)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/usb_list.hpp
    examples/pi_bench.hpp DEPS dwc2 executor pools simulation
    OUTPUT examples/${example}.out)
endforeach()
# Booted by kernel_guides_usb_qemu (platforms/aarch64-kernel).
vtr_example(NAME dwc2_pi SOURCES examples/dwc2_pi.cpp examples/usb_list.hpp
  DEPS dwc2 executor pools raspberry-pi aarch64 usb BOARD aarch64)
