cmake_minimum_required(VERSION 3.28)
project(vtr-x86-64-uefi VERSION 0.3.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_library(NAME x86_64-uefi KIND platform DEPS core random time coro executor allocators buffer pci acpi machine
    SOURCES src/entry.cpp src/machine.cpp src/isr.cpp src/console.cpp src/runtime.cpp src/entropy.cpp)
  set_source_files_properties(src/isr.cpp PROPERTIES COMPILE_OPTIONS -mgeneral-regs-only)
  # The C runtime functions must not be turned back into calls to themselves.
  set_source_files_properties(src/runtime.cpp PROPERTIES COMPILE_OPTIONS -fno-builtin)

  vtr_uefi_image(NAME boot_smoke SOURCES smoke/boot_smoke.cpp)
  vtr_qemu_test(NAME boot_smoke_qemu IMAGE boot_smoke EXPECT "vtr boot smoke: hello" TIMEOUT 60)

  vtr_uefi_image(NAME tick_demo SOURCES demo/tick_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME tick_demo_qemu IMAGE tick_demo TIMEOUT 60
    EXPECT "tick fast 5 at" "tick slow 2 at" "ticks done in" "boot: firmware"
           "interrupt handoff: 10 of 10 delivered" "device irqs 10")
  vtr_uefi_image(NAME entropy_test SOURCES tests/entropy_test.cpp DEPS x86_64-uefi random)
  # The guest sees the host's instructions; on a host without RDSEED the RDRAND fallback
  # runs. Both paths and the health checks are covered on the host by random_test with a
  # scripted fake (QEMU 8.2's TCG, which models RDSEED, has no x2APIC to boot the platform).
  vtr_qemu_test(NAME entropy_contract_qemu IMAGE entropy_test TIMEOUT 60
    EXPECT "rdrand 1" "entropy contract ok")
  vtr_uefi_image(NAME fault_demo SOURCES demo/fault_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME fault_demo_qemu IMAGE fault_demo TIMEOUT 60
    EXPECT "vtr exception 6 #UD" ARGS --expect-status 35)
  vtr_uefi_image(NAME stack_overflow_demo SOURCES demo/stack_overflow_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME stack_overflow_qemu IMAGE stack_overflow_demo TIMEOUT 60
    EXPECT "vtr: stack overflow .main stack, 256 KiB" "vtr exception 8 #DF"
    ARGS --expect-status 35)
  vtr_uefi_image(NAME memory_demo SOURCES demo/memory_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME memory_qemu IMAGE memory_demo TIMEOUT 60 EXPECT "memory demo ok")
  vtr_uefi_image(NAME mmio_demo SOURCES demo/mmio_demo.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME mmio_qemu IMAGE mmio_demo TIMEOUT 60 EXPECT "mmio demo ok")
  # Page permissions: each forbidden access ends in a diagnosed #PF, not a reset or a
  # silent success.
  foreach(fault IN ITEMS "1;null_deref;null pointer dereference"
                         "2;write_text;write to a read-only page"
                         "3;exec_data;execution of a no-execute page")
    list(GET fault 0 n)
    list(GET fault 1 name)
    list(GET fault 2 says)
    vtr_uefi_image(NAME ${name}_demo SOURCES demo/page_fault_demo.cpp DEPS x86_64-uefi)
    target_compile_definitions(${name}_demo PRIVATE VTR_FAULT=${n})
    vtr_qemu_test(NAME ${name}_qemu IMAGE ${name}_demo TIMEOUT 60
      EXPECT "vtr: ${says}" "vtr exception 14 #PF" ARGS --expect-status 35)
  endforeach()
  # The runtime's memory functions, timed in the guest (labels: not part of the test run's
  # verdict on speed; it checks the candidates' results).
  vtr_uefi_image(NAME runtime_bench SOURCES benchmarks/runtime_bench.cpp DEPS x86_64-uefi)
  vtr_qemu_test(NAME runtime_bench_qemu IMAGE runtime_bench TIMEOUT 120 EXPECT "runtime bench ok")
else()
  # Host test of the clock arithmetic (header only, no platform code).
  vtr_test(NAME tsc_math_test SOURCES tests/tsc_math_test.cpp DEPS core)
  vtr_benchmark(NAME tsc_math_bench SOURCES benchmarks/tsc_math_bench.cpp DEPS core)
  # Host test of the ExitBootServices retry rules (header only).
  vtr_test(NAME exit_boot_test SOURCES tests/exit_boot_test.cpp DEPS core)
  foreach(t tsc_math_test tsc_math_bench exit_boot_test)
    if(TARGET ${t})
      target_include_directories(${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
    endif()
  endforeach()
endif()
