# A program on every processor core of a PC without an operating system (decision 0289).
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  if(VTR_BUILD_TESTS)
    vtr_uefi_image(NAME every_core_uefi SOURCES tests/every_core_image.cpp
      DEPS ${VTR_PLATFORM} e1000 executor network net-config pools)
    target_include_directories(every_core_uefi PRIVATE ${VTR_ROOT}/examples/fridge)
    function(every_core_qemu_test name)
      add_test(NAME ${name} COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/every_core_qemu_test.py
        $<TARGET_FILE_DIR:every_core_uefi>/every_core_uefi.img --arch ${VTR_UEFI_ARCH} ${ARGN})
      set_tests_properties(${name} PROPERTIES
        LABELS "netns;qemu;build-target:every_core_uefi" TIMEOUT 300)
    endfunction()
    every_core_qemu_test(every_core_qemu --cores 4)
    every_core_qemu_test(every_core_of_one_qemu --cores 1)
  endif()
endif()
