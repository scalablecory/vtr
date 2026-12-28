cmake_minimum_required(VERSION 3.28)
project(vtr-mps2-an505 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The constrained profile's composition root (phase 8): QEMU's mps2-an505, a Cortex-M33
# with no firmware, no heap and no MMU. It owns the vector table, reset, the linker script
# and the C/C++ runtime; the machine is hal/cortex_m.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(VTR_MCU_LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld CACHE INTERNAL "")
  vtr_library(NAME mps2-an505 KIND platform DEPS core time coro executor cortex_m
      unwind
    SOURCES src/startup.cpp src/runtime.cpp ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp)
  # The memory functions must not be recognized as themselves (a loop turned into a call).
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-builtin;-fno-tree-loop-distribute-patterns")

  if(VTR_BUILD_TESTS)
    vtr_mcu_image(NAME cm_memchr SOURCES ${VTR_ROOT}/tests/freestanding/memchr.cpp DEPS mps2-an505)
    vtr_qemu_test(NAME cm_memchr_qemu IMAGE cm_memchr TIMEOUT 60 EXPECT "memchr contract ok")
    set_property(TEST cm_memchr_qemu APPEND PROPERTY LABELS "build-target:cm_memchr")
  endif()
  vtr_mcu_image(NAME cm_constrained_demo SOURCES demo/constrained_demo.cpp DEPS mps2-an505)
  vtr_qemu_test(NAME cm_constrained_qemu IMAGE cm_constrained_demo TIMEOUT 60
    EXPECT "mps2-an505: Cortex-M33" "tick fast 5 at" "tick slow 2 at"
           "interrupt handoff: 10 of 10 delivered" "frames: [0-9]+ allocated, 0 in use"
           "system pages: [0-9]+ bytes of [0-9]+ free, [0-9]+ taken" "constrained demo ok")
  set_property(TEST cm_constrained_qemu APPEND PROPERTY LABELS "build-target:cm_constrained_demo")
  # The board code of cortex_m's usage guide, booted: its example files themselves.
  set(cortex_m_examples ${CMAKE_CURRENT_LIST_DIR}/../../hal/cortex_m/examples)
  vtr_mcu_image(NAME cm_guides_demo SOURCES demo/guides_demo.cpp
    ${cortex_m_examples}/cortex_m_door.cpp ${cortex_m_examples}/cortex_m_meter.cpp
    DEPS mps2-an505)
  vtr_qemu_test(NAME cm_guides_qemu IMAGE cm_guides_demo TIMEOUT 60
    EXPECT "door: opened 1" "door: opened 2" "door: opened 3"
    "door: 3 interrupts of the clock, 3 of the switch"
    "meter: 1" "meter: 2" "meter: 3" "guides demo ok")
  vtr_mcu_image(NAME cm_held_line_demo SOURCES demo/held_line_demo.cpp DEPS mps2-an505)
  vtr_qemu_test(NAME cm_held_line_qemu IMAGE cm_held_line_demo TIMEOUT 20
    ARGS --forbid "FAILED"
    EXPECT "held and not served, others run: ok, 1 taken"
    "one more, with nothing to serve: ok, 2 taken" "the next one: ok, 3 taken"
    "two pulses on a shut line wait: ok, 4 taken" "and come as one: ok, 5 taken"
    "self_interrupt on a shut line: ok, 6 taken" "held line demo ok")
  set_property(TEST cm_held_line_qemu APPEND PROPERTY LABELS "build-target:cm_held_line_demo")
  # What setup refuses. The image was set up at its start, so each call here is a second one;
  # the board with too many lines is refused for those first.
  foreach(refusal IN ITEMS "twice|8|setup is called once"
      "lines|33|more interrupt lines than an interrupt_source has")
    string(REPLACE "|" ";" refusal "${refusal}")
    list(GET refusal 0 name)
    list(GET refusal 1 lines)
    list(GET refusal 2 says)
    vtr_mcu_image(NAME cm_setup_${name}_demo SOURCES demo/setup_demo.cpp DEPS mps2-an505)
    target_compile_definitions(cm_setup_${name}_demo PRIVATE VTR_DEMO_LINES=${lines})
    vtr_qemu_test(NAME cm_setup_${name}_qemu IMAGE cm_setup_${name}_demo TIMEOUT 20
      ARGS --expect-status 35 --forbid "setup taken" EXPECT "vtr panic: cortex-m: ${says}")
    set_property(TEST cm_setup_${name}_qemu APPEND PROPERTY
      LABELS "build-target:cm_setup_${name}_demo")
  endforeach()
  # Each failure ends in a diagnosis and an exit, not a hang or memory corruption.
  vtr_mcu_image(NAME cm_overflow_demo SOURCES demo/constrained_demo.cpp DEPS mps2-an505)
  target_compile_definitions(cm_overflow_demo PRIVATE VTR_DEMO_OVERFLOW)
  vtr_qemu_test(NAME cm_overflow_qemu IMAGE cm_overflow_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "recursing" "stack overflow .main stack limit."
                                   "vtr panic: cpu exception")
  vtr_mcu_image(NAME cm_frames_demo SOURCES demo/constrained_demo.cpp DEPS mps2-an505)
  target_compile_definitions(cm_frames_demo PRIVATE VTR_DEMO_FRAMES)
  vtr_qemu_test(NAME cm_frames_qemu IMAGE cm_frames_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "awaiting a chain of"
      "vtr panic: exception escaped the detached task exec::run .*out_of_space")
  # A console that nobody reads for 8 s, twice, as x86_64-uefi's console_stall_qemu.
  vtr_mcu_image(NAME cm_console_stall_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/console_stall_demo.cpp DEPS mps2-an505)
  vtr_qemu_test(NAME cm_console_stall_qemu IMAGE cm_console_stall_demo TIMEOUT 60
    ARGS --pause-after "nobody reads now" --pause-seconds 8 --expect-status 35
    --forbid "FAILED" EXPECT "vtr: console: [0-9]+ characters lost" "console stall: ok")
  # Costs timed in the guest (TCG: comparable between runs, not a real M33's).
  vtr_mcu_image(NAME cm_runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS mps2-an505)
  vtr_qemu_test(NAME cm_runtime_bench_qemu IMAGE cm_runtime_bench TIMEOUT 120
    EXPECT "clock read" "task switch" "runtime bench ok")
  # A second of a gpsdo::clock, in instructions, which QEMU counts (--icount): the same in
  # every run, so the bounds are a tenth above what it took (163,272 and 1,843,318).
  vtr_require(gpsdo)
  vtr_mcu_image(NAME cm_gpsdo_second SOURCES benchmarks/gpsdo_second.cpp DEPS mps2-an505 gpsdo)
  target_include_directories(cm_gpsdo_second PRIVATE
    ${VTR_ROOT}/libraries/time/gpsdo/benchmarks)
  vtr_qemu_test(NAME cm_gpsdo_second_qemu IMAGE cm_gpsdo_second TIMEOUT 60
    ARGS --icount --at-most "^clock, one second +([0-9]+)=180000"
      --at-most "^ensemble_clock<3>, besides +([0-9]+)=2030000"
    EXPECT "gpsdo second ok")
  # Footprint gate: the constrained image carries the Cortex-M backend, no other machine,
  # no firmware, no general-purpose heap (frames come from the default pool over the page
  # region: decision 0040), and no static constructors.
  if(VTR_BUILD_TESTS)
    add_test(NAME cm_constrained_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:cm_constrained_demo>
      --forbid "vtr::x86_64::" --forbid "vtr::aarch64::" --forbid "vtr::uefi::"
      --forbid "free_list_heap" --forbid "malloc" --no-init-array
      --require "vtr::cortex_m::" --require "vtr::platform::" --require "vtr::exec::"
      --require "vtr::alloc::")
    set_tests_properties(cm_constrained_footprint PROPERTIES
      LABELS "footprint;build-target:cm_constrained_demo")
  endif()
endif()
