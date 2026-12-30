# The shop as a virtual machine of Hyper-V (included by CMakeLists.txt here, which sets shop_deps).
if(NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
  return()
endif()
vtr_uefi_image(NAME shop_hyperv SOURCES image_hyperv.cpp
  DEPS ${shop_deps} ${VTR_PLATFORM} hyperv hyperv-board net-config pools)
if(VTR_BUILD_TESTS)
  # QEMU has Hyper-V's bus, and on it neither a network adapter nor the time. A real host has both.
  add_test(NAME shop_hyperv_qemu COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_LIST_DIR}/tests/image_hyperv_test.py
    $<TARGET_FILE_DIR:shop_hyperv>/shop_hyperv.img)
  set_tests_properties(shop_hyperv_qemu PROPERTIES TIMEOUT 60
    LABELS "qemu;build-target:shop_hyperv")
  vtr_qemu_test(NAME shop_hyperv_elsewhere_qemu IMAGE shop_hyperv TIMEOUT 60
    ARGS --cpu host --expect-status 35
    EXPECT "shop: not running on Hyper-V .no Hv#1 interface." "shop: ended")
endif()
