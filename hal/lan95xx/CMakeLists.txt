cmake_minimum_required(VERSION 3.28)
project(vtr-lan95xx VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The SMSC/Microchip LAN95xx USB Ethernet controllers (the Pi 3B's LAN9514) as an
# io::packet_device over any usb::host_controller (phase 13b, decision 0081). Header-only.
vtr_library(NAME lan95xx KIND driver HEADER_ONLY DEPS core buffer coro time async-io usb)
vtr_test(NAME lan95xx_test SOURCES tests/lan95xx_test.cpp DEPS lan95xx executor pools simulation)
vtr_test(NAME lan95xx_refused_test SOURCES tests/lan95xx_refused_test.cpp
  DEPS lan95xx executor pools simulation allocators)
if(TARGET lan95xx_refused_test)
  # It brings a page source of its own (vtr/allocators/testing/refused_frames.hpp).
  set_target_properties(lan95xx_refused_test PROPERTIES VTR_OWN_SYSTEM_PAGES TRUE)
  target_compile_definitions(lan95xx_refused_test PRIVATE VTR_ALLOC_SANITIZERS_TAKE_NEW=0)
endif()
# The device's coroutine frames in lan95xx_test, as linux-gcc and linux-clang build it, against
# tests/frames.json. Mirrored in libraries/platform/usb/CMakeLists.txt: change both.
set(lan95xx_frames_key "")
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_CROSSCOMPILING)
  # no key: another target's frames
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/g++-14" AND CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(lan95xx_frames_key "GNU-Debug")
elseif(CMAKE_CXX_COMPILER STREQUAL "/usr/bin/clang++-20" AND
       CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(lan95xx_frames_key "Clang-RelWithDebInfo")
endif()
if(VTR_BUILD_TESTS AND NOT CMAKE_CXX_FLAGS AND lan95xx_frames_key AND TARGET lan95xx_test)
  add_test(NAME lan95xx_frames COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/frames/frames.py
    check ${CMAKE_CURRENT_SOURCE_DIR}/tests/frames.json $<TARGET_FILE:lan95xx_test>
    ${lan95xx_frames_key})
  set_tests_properties(lan95xx_frames PROPERTIES LABELS "build-target:lan95xx_test"
    TIMEOUT 60 SKIP_RETURN_CODE 77)
endif()
vtr_fuzz(NAME lan95xx_rx_fuzz SOURCES fuzz/rx_fuzz.cpp DEPS lan95xx executor pools simulation
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus)
vtr_benchmark(NAME lan95xx_bench SOURCES benchmarks/lan95xx_bench.cpp DEPS lan95xx executor pools
  simulation)
vtr_example(NAME lan95xx_first SOURCES examples/lan95xx_first.cpp examples/wake.hpp
  examples/pi_bench.hpp DEPS lan95xx ethernet executor pools simulation
  OUTPUT examples/lan95xx_first.out FOOTPRINT lan95xx)
vtr_example(NAME lan95xx_faults SOURCES examples/lan95xx_faults.cpp examples/wake.hpp
  examples/pi_bench.hpp DEPS lan95xx ethernet executor pools simulation
  OUTPUT examples/lan95xx_faults.out)
# Compiled only: QEMU has no LAN95xx.
vtr_example(NAME lan95xx_pi SOURCES examples/lan95xx_pi.cpp examples/wake.hpp
  DEPS lan95xx ethernet executor pools dwc2 bcm2835 aarch64 machine regs usb BOARD aarch64)
foreach(t lan95xx_rx_fuzz lan95xx_bench)
  if(TARGET ${t})
    target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
  endif()
endforeach()
