cmake_minimum_required(VERSION 3.28)
project(vtr-aarch64-uefi VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

# The composition root (decisions 0025, 0036): the machine is hal/aarch64, the firmware
# hal/uefi, the description devicetree; this links them, owns efi_main, the memory
# provider and heap, and the C/C++ runtime (shared with x86_64-uefi).
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(runtime ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/runtime.cpp)
  vtr_library(NAME aarch64-uefi KIND platform
    DEPS core random time coro executor allocators buffer pci machine devicetree aarch64 uefi
      arm regs unwind throw-trace
    SOURCES src/entry.cpp src/smp.cpp ${runtime} ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/display.cpp
            ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/trace.cpp
            ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/src/frame_names.cpp)
  set_source_files_properties(${runtime} PROPERTIES COMPILE_OPTIONS -fno-builtin)
  # The display's opt-in, as on x86_64-uefi: vtr_display_efi_main as the entry.
  add_library(vtr_platform_display INTERFACE)
  add_library(vtr::platform-display ALIAS vtr_platform_display)
  target_link_libraries(vtr_platform_display INTERFACE vtr_aarch64_uefi)
  target_link_options(vtr_platform_display INTERFACE
    LINKER:-e,vtr_display_efi_main LINKER:-u,vtr_display_efi_main)

  vtr_uefi_image(NAME a64_boot_smoke SOURCES smoke/boot_smoke.cpp DEPS aarch64-uefi)
  # Timeouts are the x86 ones; vtr_qemu_test triples them for TCG.
  vtr_qemu_test(NAME a64_boot_smoke_qemu IMAGE a64_boot_smoke TIMEOUT 60
    EXPECT "vtr: AArch64 UEFI platform .EL1." "vtr: counter [0-9]+ kHz" "boot smoke ok")
  # Decision 0039: non-coherent DMA maintenance runs, windows refuse, PCI windows read.
  vtr_uefi_image(NAME a64_dma_demo SOURCES demo/dma_demo.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_dma_qemu IMAGE a64_dma_demo TIMEOUT 60
    EXPECT "dma: maintenance over 4143 bytes, data intact" "dma: window refused 1; pci windows 2"
           "dma demo ok")
  # M3 review M3A-7: interrupts keep the interrupted code's vector and FP state.
  vtr_uefi_image(NAME a64_simd_demo SOURCES demo/simd_demo.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_simd_qemu IMAGE a64_simd_demo TIMEOUT 60
    EXPECT "simd: 3 interrupts taken, vector registers kept" "simd demo ok")
  vtr_uefi_image(NAME a64_tick_demo SOURCES demo/tick_demo.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_tick_demo_qemu IMAGE a64_tick_demo TIMEOUT 60
    EXPECT "tick fast 5 at" "tick slow 2 at" "ticks done in" "boot: firmware"
           "interrupt handoff: 10 of 10 delivered" "entropy ok")
  # The memory map's regions, and the system pages growing by chunks and giving them back.
  vtr_uefi_image(NAME a64_memory_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/memory_demo.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_memory_qemu IMAGE a64_memory_demo TIMEOUT 60 EXPECT "memory demo ok")
  # The memory providers' contracts on this machine, and the page sizes that map its memory.
  vtr_uefi_image(NAME a64_paging_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/paging_demo.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_paging_qemu IMAGE a64_paging_demo TIMEOUT 60 EXPECT "paging demo ok")
  # The general heap under churn, and the page tables after it.
  vtr_uefi_image(NAME a64_gheap_demo
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/gheap_demo.cpp DEPS aarch64-uefi gheap)
  vtr_qemu_test(NAME a64_gheap_qemu IMAGE a64_gheap_demo TIMEOUT 60 EXPECT "gheap demo ok")
  # Several cores (decision 0037), the same demo as x86_64-uefi's: TCG runs one thread per
  # vCPU (qemu_run.py), so the cores race for real.
  set(smp_demo ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/smp_demo.cpp)
  vtr_uefi_image(NAME a64_smp_demo SOURCES ${smp_demo} DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_smp_qemu IMAGE a64_smp_demo TIMEOUT 60 ARGS --smp 4
    EXPECT "smp: 4 of 4 cores started" "core 3: id 3, 20 of 20 handoffs" "smp demo ok")
  # Too few pages for every core's frames: the cores without are not started (CA-5).
  vtr_uefi_image(NAME a64_smp_short_demo SOURCES ${smp_demo} DEPS aarch64-uefi)
  target_compile_definitions(a64_smp_short_demo PRIVATE VTR_SMP_SHORT)
  vtr_qemu_test(NAME a64_smp_short_qemu IMAGE a64_smp_short_demo TIMEOUT 60 ARGS --smp 4
    EXPECT "coroutine frames: " "smp short ok")
  # The cross-core doorbell: the other core's SPI wakes it (M3 review M3A-6).
  vtr_uefi_image(NAME a64_smp_doorbell_demo SOURCES ${smp_demo} DEPS aarch64-uefi sync)
  target_compile_definitions(a64_smp_doorbell_demo PRIVATE VTR_SMP_DOORBELL)
  vtr_qemu_test(NAME a64_smp_doorbell_qemu IMAGE a64_smp_doorbell_demo TIMEOUT 60
    ARGS --smp 2 EXPECT "smp doorbell: 2000 and 2000 of 2000 messages" "smp doorbell ok")
  # Four cores print at once; no line may reach the console broken (as smp_console_qemu).
  vtr_uefi_image(NAME a64_smp_console_demo SOURCES ${smp_demo} DEPS aarch64-uefi)
  target_compile_definitions(a64_smp_console_demo PRIVATE VTR_SMP_CONSOLE)
  vtr_qemu_test(NAME a64_smp_console_qemu IMAGE a64_smp_console_demo TIMEOUT 60 ARGS --smp 4
    --forbid "^(?!<([0-9]):[0-9]{3}:\\1{32}>\\r?$).*[<>].*$"
    EXPECT "<3:099:3{32}>" "smp console: 4 cores printed" "smp console ok")
  vtr_uefi_image(NAME a64_smp_overflow_demo SOURCES ${smp_demo} DEPS aarch64-uefi)
  target_compile_definitions(a64_smp_overflow_demo PRIVATE VTR_SMP_OVERFLOW)
  vtr_qemu_test(NAME a64_smp_overflow_qemu IMAGE a64_smp_overflow_demo TIMEOUT 60
    ARGS --smp 2 --expect-status 35
    EXPECT "vtr: stack overflow .core 1 stack, 256 KiB." "vtr exception sync data abort")
  # Each fault ends in a diagnosis and a panic, not a hang or a silent success.
  foreach(fault IN ITEMS "1;null_deref;null pointer dereference"
                         "2;write_text;write to a read-only page"
                         "3;exec_data;execution of a no-execute page"
                         "4;stack_overflow;stack overflow .main stack, 256 KiB."
                         "5;undefined;undefined instruction"
                         "6;handler_stack;undefined instruction in a handler")
    list(GET fault 0 n)
    list(GET fault 1 name)
    list(GET fault 2 says)
    vtr_uefi_image(NAME a64_${name}_demo SOURCES demo/fault_demo.cpp DEPS aarch64-uefi)
    target_compile_definitions(a64_${name}_demo PRIVATE VTR_FAULT=${n})
    # The trace goes through the fault into the function that failed; from a fault in a
    # handler, whose stack is not kept, no further.
    set(failed "#[0-9]+ 0x[0-9a-f]+ \\(interrupted\\) +[a-z(].*")
    if(name STREQUAL "exec_data")
      set(failed "#[0-9]+ 0x[0-9a-f]+ \\(interrupted\\)")
    elseif(name STREQUAL "handler_stack")
      list(APPEND failed "\\(in an interrupt handler: its callers are not known\\)")
    endif()
    vtr_qemu_test(NAME a64_${name}_qemu IMAGE a64_${name}_demo TIMEOUT 60
      EXPECT "vtr: ${says}|vtr exception sync ${says}" "vtr panic: unhandled exception"
      ARGS --expect-status 35 SYMBOLIZED ${failed})
  endforeach()
  # The shared runtime's word loops, timed and checked at every size and alignment.
  vtr_uefi_image(NAME a64_runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS aarch64-uefi)
  vtr_qemu_test(NAME a64_runtime_bench_qemu IMAGE a64_runtime_bench TIMEOUT 120
    EXPECT "runtime bench ok")
  # Footprint gate: an AArch64 image carries the AArch64 backend and none of the x86 one.
  if(VTR_BUILD_TESTS)
    add_test(NAME a64_footprint COMMAND ${Python3_EXECUTABLE} ${VTR_ROOT}/tools/footprint/footprint.py check
      $<TARGET_FILE:a64_boot_smoke> --forbid "vtr::x86_64::" --forbid "vtr::acpi::"
      --require "vtr::aarch64::" --require "vtr::devicetree::" --require "vtr::platform::")
    set_tests_properties(a64_footprint PROPERTIES LABELS "footprint;build-target:a64_boot_smoke")
  endif()

  # The display (decision 0108 item 28): ramfb's GOP framebuffer, drawn on with text_grid,
  # the screendump compared with the harness's rendering of the serial log; and virt with
  # no display device, which is no display and no error.
  set(display_demo ${CMAKE_CURRENT_LIST_DIR}/../uefi-common/demo/display_demo.cpp)
  vtr_uefi_image(NAME a64_display_demo SOURCES ${display_demo} DEPS aarch64-uefi text-grid)
  target_link_libraries(a64_display_demo PRIVATE vtr::platform-display)
  vtr_qemu_test(NAME a64_display_ramfb_qemu IMAGE a64_display_demo TIMEOUT 60
    EXPECT "display: [0-9]+x[0-9]+, .*write-combining" "display demo ok"
    ARGS --device ramfb --screendump-after "ready for a screendump" --screen-text)
  vtr_uefi_image(NAME a64_display_none_demo SOURCES ${display_demo} DEPS aarch64-uefi text-grid)
  target_link_libraries(a64_display_none_demo PRIVATE vtr::platform-display)
  target_compile_definitions(a64_display_none_demo PRIVATE VTR_DISPLAY_NONE)
  vtr_qemu_test(NAME a64_display_none_qemu IMAGE a64_display_none_demo TIMEOUT 60
    EXPECT "display: none .no Graphics Output Protocol." "display demo ok")
  # AAVMF's virtio-gpu GOP draws only through Blt: no framebuffer, so no display, no error.
  vtr_qemu_test(NAME a64_display_bltonly_qemu IMAGE a64_display_none_demo TIMEOUT 60
    EXPECT "display: none .GOP is PixelBltOnly" "display demo ok" ARGS --device virtio-gpu-pci)
  # An image without the display links none of it (strict pay-for-use).
  if(VTR_BUILD_TESTS)
    add_test(NAME a64_display_footprint_absent COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:a64_boot_smoke>
      --forbid "vtr::text_grid::" --forbid "vtr_display_efi_main"
      --forbid "vtr::platform::display" --forbid "locate_framebuffer"
      --forbid "map_write_combining" --forbid "map_non_cacheable")
    set_tests_properties(a64_display_footprint_absent PROPERTIES
      LABELS "footprint;build-target:a64_boot_smoke")
    # Nor the RTC's reading (rtc_seconds), which only an image that calls it links.
    add_test(NAME a64_rtc_footprint_absent COMMAND ${Python3_EXECUTABLE}
      ${VTR_ROOT}/tools/footprint/footprint.py check $<TARGET_FILE:a64_boot_smoke>
      --forbid "rtc_seconds" --forbid "pl031")
    set_tests_properties(a64_rtc_footprint_absent PROPERTIES
      LABELS "footprint;build-target:a64_boot_smoke")
  endif()
endif()
# Host tests of the machine code are in hal/aarch64, of the tree reader in devicetree.
