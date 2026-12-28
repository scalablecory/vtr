cmake_minimum_required(VERSION 3.28)
project(vtr-riscv32-virt VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The RV32 constrained profile's composition root (decision 0041): QEMU's riscv32 virt
# with no firmware, its hart given the RP2350 Hazard3 cores' ISA. It owns reset, the
# linker script and the C/C++ runtime; the machine is hal/riscv.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "riscv32")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(VTR_MCU_LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld CACHE INTERNAL "")
  vtr_library(NAME riscv32-virt KIND platform DEPS core time coro executor riscv unwind
    SOURCES src/startup.cpp src/runtime.cpp ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp)
  # The memory functions must not be recognized as themselves (a loop turned into a call).
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-builtin;-fno-tree-loop-distribute-patterns")

  if(VTR_BUILD_TESTS)
    vtr_mcu_image(NAME rv_memchr SOURCES ${VTR_ROOT}/tests/freestanding/memchr.cpp DEPS riscv32-virt)
    vtr_qemu_test(NAME rv_memchr_qemu IMAGE rv_memchr TIMEOUT 60 EXPECT "memchr contract ok")
    set_property(TEST rv_memchr_qemu APPEND PROPERTY LABELS "build-target:rv_memchr")
  endif()
  vtr_mcu_image(NAME rv_constrained_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_constrained_qemu IMAGE rv_constrained_demo TIMEOUT 60
    EXPECT "riscv32-virt: RV32" "tick fast 5 at" "tick slow 2 at"
           "interrupt handoff: 10 of 10 delivered" "frames: [0-9]+ allocated, 0 in use"
           "system pages: [0-9]+ bytes of [0-9]+ free, [0-9]+ taken" "constrained demo ok")
  set_property(TEST rv_constrained_qemu APPEND PROPERTY LABELS "build-target:rv_constrained_demo")
  # The board code of riscv's usage guide, booted: its example file itself. It ends in a
  # stack overflow.
  vtr_mcu_image(NAME rv_guides_demo SOURCES demo/guides_demo.cpp
    ${CMAKE_CURRENT_LIST_DIR}/../../hal/riscv/examples/riscv_paint.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_guides_qemu IMAGE rv_guides_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "robot: a room of 64 tiles" "robot: it is dry"
    "vtr exception 7: stack overflow \\(stack guard\\)" "vtr panic: cpu exception")
  # Each failure ends in a diagnosis and an exit, not a hang or memory corruption.
  vtr_mcu_image(NAME rv_overflow_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_overflow_demo PRIVATE VTR_DEMO_OVERFLOW)
  vtr_qemu_test(NAME rv_overflow_qemu IMAGE rv_overflow_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "recursing" "stack overflow .stack guard."
                                   "vtr panic: cpu exception")
  # The guard covers all it reserves (a store at its top) and catches loads (its bottom).
  vtr_mcu_image(NAME rv_guard_top_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_guard_top_demo PRIVATE VTR_DEMO_GUARD_TOP)
  vtr_qemu_test(NAME rv_guard_top_qemu IMAGE rv_guard_top_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "storing below the stack" "exception 7: stack overflow")
  vtr_mcu_image(NAME rv_guard_load_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_guard_load_demo PRIVATE VTR_DEMO_GUARD_LOAD)
  vtr_qemu_test(NAME rv_guard_load_qemu IMAGE rv_guard_load_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "loading from the guard" "exception 5: stack overflow")
  # Without a semihosting host (a chip with no debugger) the exit and a panic halt the
  # hart: no re-trapping report loop (review RV-1). A second hart parks (RV-8).
  vtr_qemu_test(NAME rv_halt_qemu IMAGE rv_constrained_demo TIMEOUT 60
    ARGS --halts EXPECT "constrained demo ok" "exit without a semihosting host; halted")
  vtr_qemu_test(NAME rv_overflow_halt_qemu IMAGE rv_overflow_demo TIMEOUT 60
    ARGS --halts EXPECT "stack overflow .stack guard." "vtr panic: cpu exception"
                        "exception while reporting one; halted")
  # A panic outside a trap, without semihosting: reported once, then halted.
  vtr_qemu_test(NAME rv_frames_halt_qemu IMAGE rv_frames_demo TIMEOUT 60
    ARGS --halts EXPECT "vtr panic: exception escaped the detached task exec::run .*out_of_space"
                        "exit without a semihosting host; halted")
  vtr_qemu_test(NAME rv_smp2_qemu IMAGE rv_constrained_demo TIMEOUT 60
    ARGS --smp 2 EXPECT "interrupt handoff: 10 of 10 delivered" "constrained demo ok")
  vtr_mcu_image(NAME rv_frames_demo SOURCES demo/constrained_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_frames_demo PRIVATE VTR_DEMO_FRAMES)
  vtr_qemu_test(NAME rv_frames_qemu IMAGE rv_frames_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "awaiting a chain of"
      "vtr panic: exception escaped the detached task exec::run .*out_of_space")
  # A console that nobody reads for 8 s, twice, as x86_64-uefi's console_stall_qemu.
  vtr_mcu_image(NAME rv_console_stall_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/console_stall_demo.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_console_stall_qemu IMAGE rv_console_stall_demo TIMEOUT 60
    ARGS --pause-after "nobody reads now" --pause-seconds 8 --expect-status 35
    --forbid "FAILED" EXPECT "vtr: console: [0-9]+ characters lost" "console stall: ok")
  # A device line through the PLIC: the goldfish RTC's alarm, masked until serviced.
  vtr_mcu_image(NAME rv_plic_demo SOURCES demo/plic_demo.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_plic_qemu IMAGE rv_plic_demo TIMEOUT 60
    EXPECT "PLIC source 11 on line 8" "alarm 3 after" "plic demo ok")
  vtr_mcu_image(NAME rv_plic_no_sink_demo SOURCES demo/plic_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_plic_no_sink_demo PRIVATE VTR_DEMO_NO_SINK)
  vtr_qemu_test(NAME rv_plic_no_sink_qemu IMAGE rv_plic_no_sink_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "vtr panic: plic: set the interrupt sink first")
  vtr_mcu_image(NAME rv_plic_overlap_demo SOURCES demo/plic_demo.cpp DEPS riscv32-virt)
  target_compile_definitions(rv_plic_overlap_demo PRIVATE VTR_DEMO_OVERLAP)
  vtr_qemu_test(NAME rv_plic_overlap_qemu IMAGE rv_plic_overlap_demo TIMEOUT 60
    ARGS --expect-status 35 EXPECT "vtr panic: plic: device lines overlap the software lines")
  # The SPI NOR driver on QEMU's sifive_u, whose first SPI controller has a flash part. The
  # board is this one image's: it compiles the platform's sources for it, with a console
  # through semihosting, in place of linking the library.
  vtr_mcu_image(NAME rv_spi_nor_demo SOURCES demo/spi_nor_demo.cpp src/startup.cpp src/runtime.cpp
      src/semihosting_console.cpp
    DEPS core time coro executor pools riscv regs sifive spi-nor)
  target_include_directories(rv_spi_nor_demo PRIVATE include)
  target_compile_definitions(rv_spi_nor_demo PRIVATE VTR_RV_BOARD_SIFIVE_U)
  vtr_qemu_test(NAME rv_spi_nor_sifive_u_qemu IMAGE rv_spi_nor_demo TIMEOUT 60
    ARGS --machine sifive_u --flash-check 32
    EXPECT "flash: part 9d 70 19, 32768 KiB, erased by 4096" "flash: 0x10000 .* ok"
           "flash: 0x1235000 .* ok" "flash demo ok")
  set_property(TEST rv_spi_nor_sifive_u_qemu APPEND PROPERTY LABELS "build-target:rv_spi_nor_demo")
  # Costs timed in the guest (TCG: comparable between runs, not a real Hazard3's).
  vtr_mcu_image(NAME rv_runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS riscv32-virt)
  vtr_qemu_test(NAME rv_runtime_bench_qemu IMAGE rv_runtime_bench TIMEOUT 120
    EXPECT "clock read" "task switch" "runtime bench ok")
  # Footprint gate: the constrained image carries the RISC-V backend, no other machine,
  # no firmware, no general-purpose heap and no static constructors.
  if(VTR_BUILD_TESTS)
    # The idle wait masks interrupts before its WFI, so one raised between its check and
    # the WFI stays pending and ends it (review RV-3). QEMU's TCG takes interrupts only
    # between translation blocks, so no run reaches that window: the order is read from
    # the code.
    add_test(NAME rv_idle_mask_order COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/test-runner/insn_order.py $<TARGET_FILE:rv_constrained_demo>
      --function "idle_source::wait" --first "csrrc.*mstatus" --then "\\bwfi\\b")
    add_test(NAME rv_constrained_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:rv_constrained_demo>
      --forbid "vtr::x86_64::" --forbid "vtr::aarch64::" --forbid "vtr::cortex_m::"
      --forbid "vtr::uefi::" --forbid "free_list_heap" --forbid "malloc" --no-init-array
      --forbid "vtr::riscv::plic::"
      --require "vtr::riscv::" --require "vtr::platform::" --require "vtr::exec::"
      --require "vtr::alloc::")
    set_tests_properties(rv_constrained_footprint PROPERTIES LABELS "footprint")
    _vtr_build_target(rv_idle_mask_order rv_constrained_demo)
    _vtr_build_target(rv_constrained_footprint rv_constrained_demo)
  endif()
elseif(NOT VTR_FREESTANDING)
  # rv_spi_nor_demo's twin: its checks over the register model and the model of a part.
  vtr_test(NAME rv_spi_nor_sim SOURCES sim/sim_spi_nor.cpp LABELS "sim"
    DEPS sifive spi-nor executor coro pools)
  if(TARGET rv_spi_nor_sim)
    target_include_directories(rv_spi_nor_sim PRIVATE demo)
  endif()
endif()
