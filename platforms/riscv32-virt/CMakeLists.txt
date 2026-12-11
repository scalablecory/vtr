cmake_minimum_required(VERSION 3.28)
project(vtr-riscv32-virt VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The RV32 constrained profile's composition root (decision 0041): QEMU's riscv32 virt
# with no firmware, its hart given the RP2350 Hazard3 cores' ISA. It owns reset, the
# linker script and the C/C++ runtime; the machine is hal/riscv.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(VTR_MCU_LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld CACHE INTERNAL "")
  vtr_library(NAME riscv32-virt KIND platform DEPS core time coro executor riscv
    SOURCES src/startup.cpp src/runtime.cpp)
  # The memory functions must not be recognized as themselves (a loop turned into a call).
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-builtin;-fno-tree-loop-distribute-patterns")

  vtr_mcu_image(NAME rv_constrained_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_constrained_qemu IMAGE rv_constrained_demo TIMEOUT 60
    EXPECT "riscv32-virt: RV32" "tick fast 5 at" "tick slow 2 at"
           "interrupt handoff: 10 of 10 delivered" "frames: [0-9]+ allocated, 0 in use"
           "constrained demo ok")
  # Each failure ends in a diagnosis and an exit, not a hang or memory corruption.
  vtr_mcu_image(NAME rv_overflow_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_overflow_demo PRIVATE VTR_DEMO_OVERFLOW)
  vtr_qemu_test(NAME rv_overflow_qemu IMAGE rv_overflow_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "recursing" "stack overflow .stack guard."
                                   "vtr panic: cpu exception")
  vtr_mcu_image(NAME rv_frames_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_frames_demo PRIVATE VTR_DEMO_FRAMES)
  vtr_qemu_test(NAME rv_frames_qemu IMAGE rv_frames_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "vtr panic: coroutine frame allocation failed")
  # A device line through the PLIC: the goldfish RTC's alarm, masked until serviced.
  vtr_mcu_image(NAME rv_plic_demo SOURCES demo/plic_demo.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_plic_qemu IMAGE rv_plic_demo TIMEOUT 60
    EXPECT "PLIC source 11 on line 8" "alarm 3 after" "plic demo ok")
  # Costs timed in the guest (TCG: comparable between runs, not a real Hazard3's).
  vtr_mcu_image(NAME rv_runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_runtime_bench_qemu IMAGE rv_runtime_bench TIMEOUT 120
    EXPECT "clock read" "task switch" "runtime bench ok")
  # Footprint gate: the constrained image carries the RISC-V backend, no other machine,
  # no firmware, no general-purpose heap and no static constructors.
  if(VTR_BUILD_TESTS)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME rv_constrained_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:rv_constrained_demo>
      --forbid "vtr::x86_64::" --forbid "vtr::aarch64::" --forbid "vtr::cortex_m::"
      --forbid "vtr::uefi::" --forbid "free_list_heap" --forbid "malloc" --no-init-array
      --forbid "vtr::riscv::plic::"
      --require "vtr::riscv::" --require "vtr::platform::" --require "vtr::exec::"
      --require "vtr::alloc::")
    set_tests_properties(rv_constrained_footprint PROPERTIES LABELS "footprint")
  endif()
endif()
