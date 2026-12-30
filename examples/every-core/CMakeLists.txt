# A program on every processor core of a PC without an operating system (decision 0289).
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  set(deps ${VTR_PLATFORM} e1000 executor network net-config pools)
  vtr_uefi_image(NAME ferry_uefi SOURCES ferry_image.cpp DEPS ${deps} coro sync web-json web-server)
  target_include_directories(ferry_uefi PRIVATE ${VTR_ROOT}/examples/fridge)
  if(VTR_BUILD_TESTS)
    vtr_uefi_image(NAME every_core_uefi SOURCES tests/every_core_image.cpp DEPS ${deps})
    target_include_directories(every_core_uefi PRIVATE ${VTR_ROOT}/examples/fridge)
    function(every_core_qemu_test name image script)
      add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/${script}
        $<TARGET_FILE_DIR:${image}>/${image}.img --arch ${VTR_UEFI_ARCH} ${ARGN})
      set_tests_properties(${name} PROPERTIES
        LABELS "netns;qemu;build-target:${image}" TIMEOUT 300)
    endfunction()
    every_core_qemu_test(every_core_qemu every_core_uefi every_core_qemu_test.py --cores 4)
    every_core_qemu_test(every_core_of_one_qemu every_core_uefi every_core_qemu_test.py --cores 1)
    every_core_qemu_test(ferry_qemu ferry_uefi ferry_qemu_test.py)
  endif()
  if(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
    set(hyperv_deps ${VTR_PLATFORM} hyperv-board executor network net-config)
    vtr_uefi_image(NAME ferry_hyperv_uefi SOURCES ferry_hyperv_image.cpp
      DEPS ${hyperv_deps} coro sync web-json web-server)
    if(VTR_BUILD_TESTS)
      # QEMU has Hyper-V's bus without a network adapter; a real host has both.
      vtr_uefi_image(NAME every_core_hyperv_uefi SOURCES tests/hyperv_cores_image.cpp
        DEPS ${hyperv_deps} coro)
      set(hyperv_cpu host,hv-vpindex,hv-time,hv-synic,hv-stimer)
      function(every_core_hyperv_test name cpu)
        vtr_qemu_test(NAME ${name} IMAGE every_core_hyperv_uefi TIMEOUT 60
          ARGS --smp 4 --device vmbus-bridge --cpu ${hyperv_cpu},${cpu}
          EXPECT "the first program: 80 sleeps, 0 early, 0 late, 4 stopped"
            "the second program: 80 sleeps, 0 early, 0 late, 4 stopped")
      endfunction()
      every_core_hyperv_test(every_core_hyperv_qemu hv-stimer-direct,hv-frequencies)
      # A processor as poor as they get, with timers that come as messages.
      every_core_hyperv_test(every_core_hyperv_old_apic_qemu -x2apic,-tsc-deadline)
    endif()
  endif()
endif()
