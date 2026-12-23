# Storage on QEMU (decision 0051): virtio-blk, partition tables and FAT in a bootable
# image. Bootable only; the platform is the build tree's (x86_64-uefi or aarch64-uefi).
if(VTR_FREESTANDING)
  include(${VTR_ROOT}/cmake/vtr-native.cmake)
  vtr_uefi_image(NAME storage_demo_uefi SOURCES uefi.cpp
    DEPS ${VTR_PLATFORM} virtio nvme block partition fat pools pci)
  if(VTR_BUILD_TESTS)
    set(timeout 120)
    if(VTR_UEFI_ARCH STREQUAL "aarch64")
      set(timeout 360)
    endif()
    # The guest's own bound, inside ctest's: TCG on a loaded machine needs more than the
    # script's default 100 s (it ran out at the NVMe stage at a load of 80).
    math(EXPR guest_timeout "${timeout} - 20")
    set(storage_test ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/storage_test.py
      $<TARGET_FILE_DIR:storage_demo_uefi>/storage_demo_uefi.img --arch ${VTR_UEFI_ARCH}
      --timeout ${guest_timeout})
    add_test(NAME storage_demo_uefi COMMAND ${storage_test})
    # Disks without the mark that lets the image overwrite them: not a byte changes.
    add_test(NAME storage_demo_unmarked_uefi COMMAND ${storage_test} --unmarked)
    set_tests_properties(storage_demo_uefi storage_demo_unmarked_uefi PROPERTIES
      LABELS "qemu;storage;build-target:storage_demo_uefi" TIMEOUT ${timeout}
      SKIP_RETURN_CODE 77)
  endif()
endif()
