cmake_minimum_required(VERSION 3.28)
project(vtr-rp2350-pico2 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# Programs for a Raspberry Pi Pico 2 (decision 0276): the start-up, the C and C++ runtime, the
# linker script, and vtr_pico2_image, which makes the file for the board. QEMU has no RP2350:
# the images are built and checked, not run. On a development machine the component is empty,
# and its tests run the example programs on the simulated Pico 2 of hal/pico2.
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "arm")
  include(${VTR_ROOT}/cmake/vtr-pico2.cmake)
  vtr_library(NAME rp2350-pico2 KIND platform
    DEPS core allocators coro executor unwind cortex_m pico2
    SOURCES src/startup.cpp src/runtime.cpp src/board.cpp src/serving.cpp src/lamp.cpp
      ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp)
  # The memory functions must not be recognized as themselves (a loop turned into a call).
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-builtin;-fno-tree-loop-distribute-patterns")
  target_compile_options(vtr_rp2350_pico2 PRIVATE -ffunction-sections -fdata-sections)

  if(VTR_BUILD_EXAMPLES)
    vtr_pico2_image(NAME pico2_blink SOURCES examples/blink.cpp)
    vtr_pico2_image(NAME pico2_hello SOURCES examples/hello.cpp
      ${VTR_ROOT}/hal/pico2/examples/pico2_hello_board.cpp)
    vtr_pico2_image(NAME pico2_answers SOURCES examples/answers.cpp
      ${VTR_ROOT}/hal/pico2/examples/pico2_answers_board.cpp DEPS charconv)
    vtr_pico2_image(NAME pico2_heat_lamp SOURCES examples/heat_lamp.cpp
      ${VTR_ROOT}/hal/ti/examples/ti_lamp_pico2.cpp DEPS ti gpio async-io)
    vtr_pico2_image(NAME pico2_cooler SOURCES examples/cooler.cpp
      ${VTR_ROOT}/libraries/platform/pwm/examples/pwm_pico2.cpp DEPS ti pwm async-io)
    vtr_pico2_image(NAME pico2_tea_timer SOURCES examples/tea_timer.cpp
      ${VTR_ROOT}/libraries/platform/i2s/examples/i2s_tea_pico2.cpp DEPS i2s gpio async-io)
  endif()

  if(VTR_BUILD_TESTS AND VTR_BUILD_EXAMPLES)
    foreach(image pico2_blink pico2_hello pico2_answers pico2_heat_lamp pico2_cooler
        pico2_tea_timer)
      add_test(NAME ${image}_file COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/image-builder/elf2uf2_test.py $<TARGET_FILE:${image}>
        $<TARGET_FILE_DIR:${image}>/${image}.uf2)
      set_tests_properties(${image}_file PROPERTIES LABELS "build-target:${image}")
    endforeach()
    # The start-up on a Cortex-M33 that QEMU has, and each way in which a program ends
    # (tests/rp2350_pico2_start.cpp): the vector table, the variables, the sleep with interrupts
    # masked, and what a panic says.
    foreach(case ok again early uncaught overflow fault unmasked failed ended served kept
        panicked faulty failing traced traced_task early_served)
      set(with_trace)
      if(case MATCHES "^traced")
        set(with_trace throw-trace)
      endif()
      vtr_mcu_image(NAME pico2_start_${case} SOURCES tests/rp2350_pico2_start.cpp
        DEPS rp2350-pico2 cortex_m ${with_trace}
        LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld)
      if(with_trace)
        vtr_throw_trace(pico2_start_${case})
      endif()
      target_compile_definitions(pico2_start_${case} PRIVATE VTR_CASE_${case})
      target_link_options(pico2_start_${case} PRIVATE -Wl,--defsym=vtr_test_ram=0x38000000)
    endforeach()
    vtr_qemu_test(NAME pico2_start_ok_qemu IMAGE pico2_start_ok TIMEOUT 20
      ARGS --forbid WRONG
      EXPECT "earlier program was ended: ok" "first values after it: ok"
      "finds the list's levels: ok" "before the sleep ends it: ok" "comes in the sleep ends it: ok"
      "is pending again: ok" "cause is gone: ok" "end it for good: ok" "start-up ok")
    # The entry without a reset, as a debugger may start it, and a fault before the variables have
    # their first values.
    vtr_qemu_test(NAME pico2_start_again_qemu IMAGE pico2_start_again TIMEOUT 20
      ARGS --forbid WRONG
      EXPECT "has the main stack: ok" "the first's timer: ok" "to end a sleep: ok"
      "comes in the sleep ends it: ok")
    vtr_qemu_test(NAME pico2_start_early_qemu IMAGE pico2_start_early TIMEOUT 20)
    # Each end puts the pins at rest first, and says why after it.
    vtr_qemu_test(NAME pico2_start_uncaught_qemu IMAGE pico2_start_uncaught TIMEOUT 20
      ARGS --expect-status 35 EXPECT "vtr panic: std::terminate"
      "pins at rest\\s+uncaught N3vtr10io_failureE: the crystal does not start")
    vtr_qemu_test(NAME pico2_start_overflow_qemu IMAGE pico2_start_overflow TIMEOUT 20
      ARGS --expect-status 35 EXPECT "vtr panic: the stack is full"
      "pins at rest\\s+vtr exception 0000000[36]: cfsr 00100000")
    vtr_qemu_test(NAME pico2_start_fault_qemu IMAGE pico2_start_fault TIMEOUT 20
      ARGS --expect-status 35 EXPECT "vtr panic: cpu exception"
      "pins at rest\\s+vtr exception 00000003: cfsr 00010000 .* pc 1000")
    vtr_qemu_test(NAME pico2_start_unmasked_qemu IMAGE pico2_start_unmasked TIMEOUT 20
      ARGS --expect-status 35 EXPECT
      "pins at rest\\s+vtr panic: an interrupt was taken: .* keeps them masked")
    vtr_qemu_test(NAME pico2_start_failed_qemu IMAGE pico2_start_failed TIMEOUT 20
      ARGS --expect-status 35 EXPECT "pins at rest\\s+vtr panic: the program ended with a failure")
    vtr_qemu_test(NAME pico2_start_ended_qemu IMAGE pico2_start_ended TIMEOUT 20
      ARGS --forbid "vtr panic" EXPECT "pins at rest")
    # A part that goes on after the end, and the words that it keeps over the next start.
    vtr_qemu_test(NAME pico2_start_served_qemu IMAGE pico2_start_served TIMEOUT 20
      ARGS --forbid "vtr panic" EXPECT "pins at rest\\s+it is over\\s+served\\s+served")
    vtr_qemu_test(NAME pico2_start_kept_qemu IMAGE pico2_start_kept TIMEOUT 20
      ARGS --forbid WRONG EXPECT "in a fresh memory: ok"
      "it is over\\s+vtr panic: the program ended" "the program before are here: ok"
      "build [1-9a-f][0-9a-f]+")
    # The handler of a panic serves the part beside the lamp. A part that faults or panics itself is
    # asked once, and the lamp goes on; one is never asked when no variable has its value yet.
    vtr_qemu_test(NAME pico2_start_panicked_qemu IMAGE pico2_start_panicked TIMEOUT 20
      EXPECT "pins at rest\\s+it is over\\s+vtr panic: the program's own"
      "own\\s+served\\s+served\\s+served\\s+the lamp goes on")
    foreach(case faulty failing)
      vtr_qemu_test(NAME pico2_start_${case}_qemu IMAGE pico2_start_${case} TIMEOUT 20
        ARGS --forbid "served" --forbid "asked\\s+(pins at rest\\s+)?the part is asked"
        EXPECT "it is over\\s+the part is asked" "the lamp goes on")
    endforeach()
    vtr_qemu_test(NAME pico2_start_early_served_qemu IMAGE pico2_start_early_served TIMEOUT 20
      ARGS --forbid "served" --forbid "it is over" EXPECT "the lamp goes on")
    # The trace of an exception is one of the last words, and comes after the pins.
    foreach(case traced traced_task)
      vtr_qemu_test(NAME pico2_start_${case}_qemu IMAGE pico2_start_${case} TIMEOUT 20
        ARGS --expect-status 35
        EXPECT "pins at rest\\s+it is over\\s+terminate, with this exception:")
    endforeach()
    # A program for each part of a list: it has that part and none of the others.
    set(part_adc "vtr::rp2350::adc_block")
    set(part_spi "vtr::rp2350::spi_master")
    set(part_text "vtr::usb_device::serial")
    set(part_typing "vtr::usb_device::typing")
    set(has_lamp)
    set(has_adc adc)
    set(has_temperature adc)
    set(has_spi spi)
    set(has_text text)
    set(has_typing text typing)
    foreach(program lamp adc temperature spi text typing)
      vtr_mcu_image(NAME pico2_part_${program} SOURCES tests/rp2350_pico2_parts.cpp
        DEPS rp2350-pico2 pico2 adc spi LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld)
      target_compile_definitions(pico2_part_${program} PRIVATE VTR_PART=VTR_PART_${program})
      set(names)
      foreach(part adc spi text typing)
        if(part IN_LIST has_${program})
          list(APPEND names --require "${part_${part}}")
        else()
          list(APPEND names --forbid "${part_${part}}")
        endif()
      endforeach()
      add_test(NAME pico2_part_${program}_footprint COMMAND ${Python3_EXECUTABLE}
        ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_part_${program}>
        ${names} --forbid "::testing::" --forbid "malloc" --forbid "vtr::rp2350::dma")
      set_tests_properties(pico2_part_${program}_footprint PROPERTIES
        LABELS "footprint;build-target:pico2_part_${program}")
    endforeach()
    # What the runtime costs in instructions, which QEMU counts: the same in every run.
    vtr_mcu_image(NAME pico2_runtime_bench SOURCES benchmarks/runtime_bench.cpp
      DEPS rp2350-pico2 cortex_m LINKER_SCRIPT ${CMAKE_CURRENT_LIST_DIR}/link.ld)
    target_link_options(pico2_runtime_bench PRIVATE -Wl,--defsym=vtr_test_ram=0x38000000)
    vtr_qemu_test(NAME pico2_runtime_bench_qemu IMAGE pico2_runtime_bench TIMEOUT 60
      ARGS --icount --forbid WRONG EXPECT "runtime bench ok")
    # A program has what is in its list and nothing else: no I2C, PWM, PIO or serial port, no
    # other board, and no heap.
    add_test(NAME pico2_blink_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_blink>
      --forbid "vtr::cortex_m::" --forbid "vtr::designware::" --forbid "vtr::arm::"
      --forbid "vtr::ti::" --forbid "vtr::rp2350::pio" --forbid "vtr::rp2350::dma"
      --forbid "vtr::rp2350::spi" --forbid "::testing::" --forbid "malloc"
      --require "vtr::pico2::" --require "vtr::rp2350::" --require "vtr::exec::"
      --forbid "vtr::usb_device::" --forbid "vtr_pico2_last_words"
      --require "vtr_pico2_begin" --require "vtr_pico2_rest")
    set_tests_properties(pico2_blink_footprint PROPERTIES
      LABELS "footprint;build-target:pico2_blink")
    add_test(NAME pico2_hello_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_hello>
      --forbid "vtr::cortex_m::" --forbid "vtr::ti::" --forbid "vtr::rp2350::pio"
      --forbid "vtr::rp2350::dma" --forbid "vtr::rp2350::spi" --forbid "vtr::pico2::text_t"
      --forbid "vtr::pico2::i2c_t" --forbid "vtr::pico2::pwm_t" --forbid "::testing::"
      --forbid "vprintf" --forbid "malloc" --require "vtr::usb_device::serial"
      --require "vtr::rp2350::usb_controller" --require "vtr_pico2_last_words"
      --require "vtr_pico2_after_end")
    set_tests_properties(pico2_hello_footprint PROPERTIES
      LABELS "footprint;build-target:pico2_hello")
    add_test(NAME pico2_heat_lamp_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_heat_lamp>
      --forbid "vtr::cortex_m::" --forbid "vtr::rp2350::pio" --forbid "vtr::rp2350::dma"
      --forbid "vtr::rp2350::spi" --forbid "::testing::" --forbid "malloc"
      --require "vtr::pico2::i2c_t" --require "vtr::pico2::text_t" --require "vtr::ti::")
    set_tests_properties(pico2_heat_lamp_footprint PROPERTIES
      LABELS "footprint;build-target:pico2_heat_lamp")
    add_test(NAME pico2_cooler_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_cooler>
      --forbid "vtr::cortex_m::" --forbid "vtr::rp2350::pio" --forbid "vtr::rp2350::dma"
      --forbid "vtr::rp2350::spi" --forbid "vtr::pico2::input_t" --forbid "::testing::"
      --forbid "malloc" --require "vtr::pico2::pwm_t" --require "vtr::pico2::watchdog_t"
      --require "vtr::ti::")
    set_tests_properties(pico2_cooler_footprint PROPERTIES
      LABELS "footprint;build-target:pico2_cooler")
    add_test(NAME pico2_tea_timer_footprint COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:pico2_tea_timer>
      --forbid "vtr::cortex_m::" --forbid "vtr::rp2350::spi" --forbid "vtr::pico2::text_t"
      --forbid "vtr::pico2::i2c_t" --forbid "vtr::pico2::pwm_t" --forbid "::testing::"
      --forbid "malloc" --require "vtr::rp2350::i2s_transmitter" --require "vtr::i2s::"
      --require "vtr::rp2350::dma" --require "vtr::rp2350::pio")
    set_tests_properties(pico2_tea_timer_footprint PROPERTIES
      LABELS "footprint;build-target:pico2_tea_timer")
  endif()
else()
  vtr_library(NAME rp2350-pico2 KIND platform HEADER_ONLY DEPS pico2)
  vtr_test(NAME rp2350_pico2_examples_test SOURCES tests/rp2350_pico2_examples_test.cpp
    DEPS rp2350-pico2 pico2)
  if(VTR_BUILD_TESTS AND NOT VTR_FREESTANDING)
    add_test(NAME elf2uf2_test COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/image-builder/elf2uf2_test.py)
    set_tests_properties(elf2uf2_test PROPERTIES LABELS build-nothing)
  endif()
endif()
