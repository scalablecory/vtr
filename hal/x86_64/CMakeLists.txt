cmake_minimum_required(VERSION 3.28)
project(vtr-x86-64 VERSION 0.1.0 LANGUAGES CXX)
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/vtr.cmake)

set(x86_64_deps core random time executor async-io buffer pci machine crypto)
if(VTR_FREESTANDING AND CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  vtr_library(NAME x86_64 KIND machine DEPS ${x86_64_deps}
    SOURCES src/machine.cpp src/isr.cpp src/console.cpp src/entropy.cpp src/smp.cpp
            src/unwind_registers.cpp src/xapic.cpp src/isr_xapic.cpp src/interrupted_frames.cpp)
  set_source_files_properties(src/isr.cpp src/isr_xapic.cpp PROPERTIES
    COMPILE_OPTIONS -mgeneral-regs-only)
  # Booted tests need a composition root: platforms/x86_64-uefi has them (mmio_qemu,
  # fault_demo_qemu, the page-fault demos, entropy_contract_qemu, tick_demo_qemu).
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  # On an x86-64 host: the clock arithmetic and the unprivileged instructions (CPUID,
  # RDSEED, RDRAND). Nothing here touches privileged state.
  vtr_library(NAME x86_64 KIND machine DEPS ${x86_64_deps}
    SOURCES src/entropy.cpp src/unwind_registers.cpp)
  # The unwinder on this binary's own frames and compiler-emitted tables.
  vtr_test(NAME x86_64_unwind_frames_test SOURCES tests/x86_64_unwind_frames_test.cpp
    DEPS x86_64 unwind)
  vtr_test(NAME tsc_math_test SOURCES tests/tsc_math_test.cpp DEPS x86_64)
  # When the idle source writes its timer's register: the same header the image compiles.
  vtr_test(NAME x86_64_deadline_test SOURCES tests/x86_64_deadline_test.cpp DEPS x86_64 random)
  vtr_test(NAME x86_64_hypervisor_test SOURCES tests/x86_64_hypervisor_test.cpp DEPS x86_64)
  vtr_test(NAME x86_64_entropy_test SOURCES tests/entropy_test.cpp DEPS x86_64 random)
  vtr_test(NAME x86_64_crypto_features_test SOURCES tests/crypto_features_test.cpp
    DEPS x86_64 crypto)
  # The formatter only: console.cpp's port I/O would fault in user mode, so a test that
  # passes shows formatting never reached the port.
  vtr_test(NAME x86_64_console_test SOURCES tests/console_test.cpp src/console.cpp DEPS x86_64)
  # The page tables as data: the test has its own forget_translation, the one privileged
  # instruction on that path.
  vtr_test(NAME x86_64_page_tables_test SOURCES tests/x86_64_page_tables_test.cpp
    src/machine.cpp src/console.cpp DEPS x86_64 random)
  vtr_benchmark(NAME tsc_math_bench SOURCES benchmarks/tsc_math_bench.cpp DEPS x86_64)
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
  # The guide's program; platforms/x86_64-uefi boots it (guides_qemu).
  vtr_example(NAME x86_64_strobe SOURCES examples/x86_64_strobe.cpp DEPS x86_64 BOARD x86_64)
endif()
