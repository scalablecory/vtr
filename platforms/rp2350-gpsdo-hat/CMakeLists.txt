cmake_minimum_required(VERSION 3.28)
project(vtr-rp2350-gpsdo-hat VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The GPSDO HAT's firmware (plan/adhoc/gpsdo-hat.md items F3 and F4): a vtr image for the
# HAT's RP2350, composed here. The composition (include/vtr/gpsdo_hat/) is portable and
# templated over its board; the RP2350 board and the image are the constrained profile's
# (the Cortex-M33 build), and the simulated twin runs the same composition on any host.
vtr_library(NAME rp2350-gpsdo-hat KIND platform HEADER_ONLY
  DEPS core fmath gpsdo servo nmea hatproto serial-bus sciosense ti rp2350)

vtr_test(NAME gpsdo_hat_byte_ring_test SOURCES tests/rp2350_gpsdo_hat_byte_ring_test.cpp
  DEPS rp2350-gpsdo-hat)
vtr_fuzz(NAME gpsdo_hat_commands_fuzz SOURCES fuzz/commands_fuzz.cpp DEPS rp2350-gpsdo-hat
  CORPUS ${CMAKE_CURRENT_SOURCE_DIR}/fuzz/commands_corpus)

# The twin (F4): the composition on the drivers' register models, behind which the L8
# clock model runs the HAT; closed loop from power-on, with faults, fixed seeds.
vtr_test(NAME gpsdo_hat_twin_test SOURCES tests/twin_test.cpp
  DEPS rp2350-gpsdo-hat clocksim)
vtr_benchmark(NAME gpsdo_hat_bench SOURCES benchmarks/second_bench.cpp
  DEPS rp2350-gpsdo-hat clocksim)
# The twin runs the loop for simulated hours through header-only code: optimized in every
# preset, as gpsdo_test is (-ffp-contract=off keeps the arithmetic as written). 288 s at
# -O0 under the outer tier's load, 21 s at -O2 alone at load 4 (2026-12-13).
vtr_test(NAME gpsdo_hat_pi_test SOURCES tests/rp2350_gpsdo_hat_pi_test.cpp
  DEPS rp2350-gpsdo-hat clocksim)
if(TARGET gpsdo_hat_twin_test)
  target_compile_options(gpsdo_hat_twin_test PRIVATE -O2)
  target_compile_options(gpsdo_hat_pi_test PRIVATE -O2)
endif()

# The image (F3): the Cortex-M33 build, the constrained profile's compiler and 32-bit
# rules, linked at the RP2350's flash with its IMAGE_DEF; link.ld fails the link past the
# flash or RAM budget. QEMU has no RP2350, so it is built and checked, not run (item F5
# runs the board-independent part on qemu-cortex-m).
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_require(rp2350)
  vtr_mcu_image(NAME gpsdo_hat_fw LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld
    SOURCES src/startup.cpp src/runtime.cpp src/main.cpp DEPS rp2350-gpsdo-hat rp2350)
  # The memory functions must not be recognized as themselves (a loop turned into a call).
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-builtin;-fno-tree-loop-distribute-patterns")
  target_compile_options(gpsdo_hat_fw PRIVATE -ffunction-sections -fdata-sections)
  if(VTR_BUILD_TESTS)
    # Footprint: the composition and the chip's drivers, nothing of the twin, the
    # simulated buses, another machine or a heap, and no static constructors.
    add_test(NAME gpsdo_hat_fw_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:gpsdo_hat_fw>
      --forbid "vtr::clocksim::" --forbid "vtr::serial_bus::sim::" --forbid "::testing::"
      --forbid "vtr::cortex_m::" --forbid "vtr::x86_64::" --forbid "vtr::platform::"
      --forbid "vtr::alloc::" --forbid "malloc" --no-init-array
      --require "vtr::gpsdo_hat::" --require "vtr::gpsdo::discipline::"
      --require "vtr::rp2350::" --require "vtr::sciosense::" --require "vtr::ti::"
      --require "vtr::nmea::" --require "vtr::hatproto::")
    set_tests_properties(gpsdo_hat_fw_footprint PROPERTIES
      LABELS "footprint;build-target:gpsdo_hat_fw")
  endif()
endif()
