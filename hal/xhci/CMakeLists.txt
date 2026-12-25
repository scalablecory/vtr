cmake_minimum_required(VERSION 3.28)
project(vtr-xhci VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The xHCI host controller (phase 13f, decision 0091): QEMU's qemu-xhci, the Pi 4's VL805
# and the Pi 5's RP1 controllers. A usb::host_controller with a usb::root_hub per root
# port. Header-only.
vtr_library(NAME xhci KIND driver HEADER_ONLY DEPS core allocators buffer async-io machine regs time usb
  barrier)
vtr_test(NAME xhci_test SOURCES tests/xhci_test.cpp tests/xhci_error_test.cpp
  tests/xhci_caps_test.cpp tests/xhci_quarantine_test.cpp
  tests/xhci_restart_test.cpp tests/xhci_pages_test.cpp
  tests/xhci_hub_loss_test.cpp tests/xhci_configure_test.cpp DEPS xhci executor pools simulation)
vtr_test(NAME xhci_storage_test SOURCES tests/xhci_storage_test.cpp DEPS xhci executor pools
  simulation)
vtr_test(NAME xhci_next_port_test SOURCES tests/xhci_next_port_test.cpp
  DEPS xhci executor pools simulation)
vtr_test(NAME xhci_shared_bus_test SOURCES tests/xhci_shared_bus_test.cpp
  DEPS xhci executor pools simulation)
vtr_test(NAME xhci_root_watch_test SOURCES tests/xhci_root_watch_test.cpp
  DEPS xhci executor pools simulation)
vtr_test(NAME xhci_sockets_test SOURCES tests/xhci_sockets_test.cpp
  DEPS xhci executor pools simulation)
vtr_test(NAME xhci_controller_test SOURCES tests/xhci_controller_test.cpp
  DEPS xhci executor pools simulation pci)
foreach(t xhci_next_port_test xhci_shared_bus_test xhci_root_watch_test xhci_sockets_test)
  if(TARGET ${t}) # a page source of its own (vtr/allocators/testing/refused_frames.hpp)
    set_target_properties(${t} PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
    target_compile_definitions(${t} PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
  endif()
endforeach()
vtr_fuzz(NAME xhci_event_fuzz SOURCES fuzz/event_fuzz.cpp DEPS xhci executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_fuzz(NAME xhci_caps_fuzz SOURCES fuzz/caps_fuzz.cpp DEPS xhci executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/caps_corpus)
vtr_benchmark(NAME xhci_bench SOURCES benchmarks/xhci_bench.cpp DEPS xhci executor pools
  simulation)
vtr_example(NAME xhci_first SOURCES examples/xhci_first.cpp examples/xhci_ports.hpp
  examples/xhci_bench.hpp DEPS xhci executor simulation OUTPUT examples/xhci_first.out
  FOOTPRINT xhci)
foreach(example xhci_watch xhci_stick xhci_drawer xhci_faults)
  vtr_example(NAME ${example} SOURCES examples/${example}.cpp examples/xhci_ports.hpp
    examples/xhci_bench.hpp DEPS xhci executor simulation OUTPUT examples/${example}.out)
endforeach()
# Booted by kernel_guides_virt_qemu (platforms/aarch64-kernel) and guides_qemu
# (platforms/x86_64-uefi).
vtr_example(NAME xhci_board SOURCES examples/xhci_board.cpp examples/xhci_board.hpp
  examples/xhci_ports.hpp DEPS xhci executor pci aarch64 BOARD aarch64)
vtr_example(NAME xhci_pc SOURCES examples/xhci_pc.cpp examples/xhci_board.hpp
  examples/xhci_ports.hpp DEPS xhci executor pci x86_64 BOARD x86_64)
if(TARGET xhci_caps_fuzz) # caps_model.hpp
  target_include_directories(xhci_caps_fuzz PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
foreach(t xhci_test xhci_storage_test xhci_next_port_test xhci_shared_bus_test xhci_root_watch_test
    xhci_controller_test)
  if(TARGET ${t}) # the model checks a dma_wmb before each doorbell (decision 0095)
    target_compile_definitions(${t} PRIVATE VTR_BARRIER_TRACE)
  endif()
endforeach()
