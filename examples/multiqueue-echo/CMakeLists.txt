# One VirtIO queue pair per core (decision 0037): a UDP echo image whose every core serves
# its own pair. Bootable only; the platform is the build tree's (x86_64-uefi or aarch64-uefi).
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME mq_echo_uefi SOURCES uefi.cpp
    DEPS ${VTR_PLATFORM} virtio executor pools pci)
  # Several cores: not in a single-core build (kvm-x86_64-1core, VTR_MAX_CORES 1).
  if(VTR_BUILD_TESTS AND NOT VTR_MAX_CORES EQUAL 1)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME mq_echo_uefi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/mq_echo_test.py
      $<TARGET_FILE_DIR:mq_echo_uefi>/mq_echo_uefi.img --arch ${VTR_UEFI_ARCH} --cores 4)
    set_tests_properties(mq_echo_uefi PROPERTIES LABELS "netns;qemu" TIMEOUT 300)
  endif()
endif()
# The per-core loop (echo.hpp) on a hosted executor: its pool-empty wait.
vtr_test(NAME mq_echo_test SOURCES tests/echo_test.cpp DEPS executor pools simulation)
